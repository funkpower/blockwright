#include "link.h"

#include "tools.h"

#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QLockFile>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace bwmcp {

namespace {

constexpr int kAnswerBytes = 64 << 20;  // the most an answer may hold
constexpr int kAnswerMs = 60'000;
constexpr int kConnectMs = 2'000;
constexpr int kUnreadBytes = 64 << 20;  // answers a client may leave unread

QByteArray line(const QJsonObject& o) { return QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n'; }

QString plain(const QString& name) {
    QString out;
    for (const QChar c : name.simplified())
        if (c.isPrint())
            out += c;
    return out.left(40).trimmed();
}

#ifdef _WIN32
// A pipe's name can be taken by anyone first, so the editor makes a random
// one and leaves it in the user's own application data, where another user
// can't write.
QString nameFile() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/blockwright-agent/link";
}

QString serverName(bool making, QString* error) {
    if (!making) {
        QFile f(nameFile());
        return f.open(QIODevice::ReadOnly) ? QString::fromLatin1(f.read(200)).trimmed() : QString();
    }
    const QString name = "blockwright-" + QUuid::createUuid().toString(QUuid::Id128);
    QDir().mkpath(QFileInfo(nameFile()).path());
    QSaveFile f(nameFile());
    if (!f.open(QIODevice::WriteOnly) || f.write(name.toLatin1()) < 0 || !f.commit()) {
        *error = f.errorString();
        return {};
    }
    return name;
}

// Held by the window that takes agents, for as long as it does.
QString lockFile() { return QFileInfo(nameFile()).path() + "/lock"; }

// The pipe's own access list says who may open it. A pipe of a name left by
// a window that died could be anyone's, so what answers has to be the process
// that holds the lock.
bool sameUser(QLocalSocket*) { return true; }
bool isEditor(QLocalSocket* socket) {
    ULONG answering = 0;
    qint64 holding = 0;
    QString host, app;
    return GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(socket->socketDescriptor()), &answering) &&
           QLockFile(lockFile()).getLockInfo(&holding, &host, &app) && holding == qint64(answering);
}
#else
// A socket in a directory of its own that only this user can enter.
QString serverName(bool making, QString* error) {
    QString runtime;
#ifdef __linux__
    // an MCP client may start the command without the variable that names it
    if (qEnvironmentVariableIsEmpty("XDG_RUNTIME_DIR"))
        runtime = QStringLiteral("/run/user/%1").arg(::geteuid());
    if (!QFileInfo(runtime).isDir())
#endif
        runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty()) {
        *error = QStringLiteral("there is no runtime directory for this user");
        return {};
    }
    const QString dir = runtime + "/blockwright-agent";  // one nothing else of Blockwright's is in
    const QByteArray path = QFile::encodeName(dir);
    if (making) {
        QDir().mkpath(runtime);
        ::mkdir(path.constData(), 0700);
    }
    struct stat st;
    if (::lstat(path.constData(), &st) != 0)
        return {};
    if (!S_ISDIR(st.st_mode) || st.st_uid != ::geteuid() || (st.st_mode & 077) != 0) {
        *error = dir + QStringLiteral(" isn't a directory only this user can open");
        return {};
    }
    return dir + "/agent.sock";
}

// Held by the window that takes agents, for as long as it does.
QString lockFile(const QString& socket) { return QFileInfo(socket).path() + "/lock"; }

bool sameUser(QLocalSocket* socket) {
    const int fd = int(socket->socketDescriptor());
#ifdef __linux__
    struct ucred peer {};
    socklen_t size = sizeof peer;
    return ::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && peer.uid == ::geteuid();
#else
    uid_t uid = 0;
    gid_t gid = 0;
    return ::getpeereid(fd, &uid, &gid) == 0 && uid == ::geteuid();
#endif
}
bool isEditor(QLocalSocket* socket) { return sameUser(socket); }
#endif

} // namespace

LinkServer::LinkServer(Call call, QObject* parent) : QObject(parent), call_(std::move(call)) {
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    server_.setMaxPendingConnections(kMaxClients);
    connect(&server_, &QLocalServer::newConnection, this, &LinkServer::accept);
    next_.setSingleShot(true);
    next_.setInterval(0);
    connect(&next_, &QTimer::timeout, this, &LinkServer::readNext);
}

LinkServer::~LinkServer() {
    disconnect(&server_, nullptr, this, nullptr);
    for (QLocalSocket* s : clients_.keys())
        disconnect(s, nullptr, this, nullptr);
}

bool LinkServer::listen(QString* error) {
    if (server_.isListening())
        return true;
#ifdef _WIN32
    QDir().mkpath(QFileInfo(nameFile()).path());
    auto lock = std::make_unique<QLockFile>(lockFile());
#else
    const QString name = serverName(true, error);
    if (name.isEmpty())
        return false;
    auto lock = std::make_unique<QLockFile>(lockFile(name));
#endif
    lock->setStaleLockTime(0);  // stale only when the process that made it is gone
    bool locked = lock->tryLock(0);
    if (!locked) {
        // one cut short while it was written names no process
        const QFileInfo left(lock->fileName());
        if (left.exists() && left.size() == 0 && left.lastModified().secsTo(QDateTime::currentDateTime()) > 5 &&
            QFile::remove(left.filePath()))
            locked = lock->tryLock(0);
    }
    if (!locked) {
        *error = lock->error() == QLockFile::LockFailedError ? tr("another Blockwright window already takes agents")
                                                             : tr("its lock file can't be made");
        return false;
    }
#ifdef _WIN32
    const QString name = serverName(true, error);
    if (name.isEmpty())
        return false;
#else
    QLocalServer::removeServer(name);  // what one that died left
#endif
    if (!server_.listen(name)) {
        *error = server_.errorString();
        return false;
    }
    lock_ = std::move(lock);
    return true;
}

void LinkServer::close() {
    server_.close();
    lock_.reset();
    for (QLocalSocket* s : clients_.keys())
        drop(s);
}

QStringList LinkServer::clients() const {
    QStringList names;
    for (const Client& c : clients_)
        if (!c.name.isEmpty())
            names << c.name;
    names.sort();
    return names;
}

void LinkServer::accept() {
    while (QLocalSocket* s = server_.nextPendingConnection()) {
        if (!sameUser(s) || clients_.size() >= kMaxClients) {
            s->abort();
            s->deleteLater();
            continue;
        }
        // what comes in while a call is answered waits in the system's buffer
        s->setReadBufferSize(kMaxMessageBytes + 2);
        clients_.insert(s, Client{++lastId_, {}, {}});
        connect(s, &QLocalSocket::readyRead, &next_, qOverload<>(&QTimer::start));
        connect(s, &QLocalSocket::disconnected, this, [this, s] { drop(s); });
        next_.start();
    }
}

void LinkServer::drop(QLocalSocket* socket) {
    if (!clients_.contains(socket))
        return;
    const bool named = !clients_.take(socket).name.isEmpty();
    disconnect(socket, nullptr, this, nullptr);
    socket->abort();
    socket->deleteLater();
    if (named)
        emit clientsChanged();
}

// One client's turn: the one that has waited longest, then the window's own
// events before the next.
void LinkServer::readNext() {
    QLocalSocket* next = nullptr;
    int waiting = 0;
    for (auto it = clients_.cbegin(); it != clients_.cend(); ++it) {
        if (!it.key()->bytesAvailable() && !it->in.contains('\n'))
            continue;
        ++waiting;
        if (!next || it->turn < clients_[next].turn)
            next = it.key();
    }
    if (!next)
        return;
    clients_[next].turn = ++turns_;
    if (waiting > 1)
        next_.start();
    read(next);
}

void LinkServer::read(QLocalSocket* socket) {
    while (clients_.contains(socket)) {
        Client& c = clients_[socket];
        c.in += socket->read(qint64(kMaxMessageBytes) + 2 - c.in.size());
        const qsizetype end = c.in.indexOf('\n');
        if (end < 0) {
            if (std::size_t(c.in.size()) > kMaxMessageBytes)
                drop(socket);
            return;
        }
        const QJsonObject o = QJsonDocument::fromJson(c.in.left(end)).object();
        c.in.remove(0, end + 1);
        if (c.name.isEmpty()) {
            if (o["blockwright"].toInt() != kVersion) {
                socket->write(line(toolError("the editor and blockwright-cli are of different versions")));
                socket->flush();
                drop(socket);
                return;
            }
            const QString name = plain(o["client"].toString());
            c.name = name.isEmpty() ? tr("an agent") : name;
            socket->write(line({{"blockwright", kVersion}}));
            emit clientsChanged();
            continue;
        }
        if (c.in.contains('\n') || socket->bytesAvailable())
            next_.start();
        const QJsonObject answer = call_(c.id, o["tool"].toString(), o["arguments"].toObject());
        if (clients_.contains(socket)) {
            socket->write(line(answer));
            if (socket->bytesToWrite() > kUnreadBytes)
                drop(socket);
        }
        return;
    }
}

LinkClient::LinkClient() = default;
LinkClient::~LinkClient() = default;

std::string LinkClient::connect() {
    QString error;
    const QString name = serverName(false, &error);
    if (!error.isEmpty())
        return error.toStdString();
    socket_ = std::make_unique<QLocalSocket>();
    if (!name.isEmpty())
        socket_->connectToServer(name);
    if (name.isEmpty() || !socket_->waitForConnected(kConnectMs)) {
        socket_.reset();
        return "Blockwright isn't running, or doesn't take agents: the person turns that on with Edit > Allow AI "
               "Agents to Connect";
    }
    if (!isEditor(socket_.get())) {
        socket_.reset();
        return "what answers on the editor's socket isn't the editor";
    }
    socket_->write(line({{"blockwright", LinkServer::kVersion}, {"client", name_}}));
    return {};
}

QJsonObject LinkClient::call(const QString& tool, const QJsonObject& arguments) {
    const auto readLine = [&](QJsonObject* out) {
        const QDeadlineTimer until(kAnswerMs);
        while (!socket_->canReadLine()) {
            if (socket_->bytesAvailable() > kAnswerBytes || until.hasExpired() ||
                !socket_->waitForReadyRead(int(until.remainingTime())))
                return false;
        }
        *out = QJsonDocument::fromJson(socket_->readLine()).object();
        return !out->isEmpty();
    };
    const auto lost = [&] {
        socket_.reset();
        return toolError("the editor closed the connection or didn't answer; read the document again before you edit, "
                         "since the last call may have been applied");
    };
    if (socket_)
        socket_->waitForReadyRead(0);  // notices an editor that has gone
    if (socket_ && socket_->state() != QLocalSocket::ConnectedState)
        socket_.reset();
    if (!socket_) {
        if (const std::string why = connect(); !why.empty())
            return toolError(why);
        QJsonObject hello;
        if (!readLine(&hello)) {
            socket_.reset();
            return toolError("the editor didn't answer");
        }
        if (!hello.contains("blockwright")) {
            socket_.reset();
            return hello;
        }
    }
    const QByteArray request = line({{"tool", tool}, {"arguments", arguments}});
    if (std::size_t(request.size()) > kMaxMessageBytes)
        return toolError("the call is over " + std::to_string(kMaxMessageBytes) + " bytes");
    socket_->write(request);
    QJsonObject answer;
    return readLine(&answer) ? answer : lost();
}

} // namespace bwmcp
