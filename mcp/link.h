#pragma once
// The live link (PLAN §9, #763): a socket on this machine that only the same
// user can open, on which the editor takes tool calls for its open document
// from `blockwright-cli mcp`. Nothing listens on a network.
//
// Each side sends JSON objects, one a line: first {"blockwright": kVersion,
// "client": the agent's name} and the same back from the editor, then
// {"tool": name, "arguments": {...}}, answered by the tool's result.

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QLocalServer>
#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>
#include <memory>

class QLocalSocket;
class QLockFile;

namespace bwmcp {

// The editor's side. Off until listen().
class LinkServer : public QObject {
    Q_OBJECT
public:
    static constexpr int kVersion = 1;
    static constexpr int kMaxClients = 8;
    // `connection` tells one client's calls from another's.
    using Call = std::function<QJsonObject(int connection, const QString& tool, const QJsonObject& arguments)>;

    explicit LinkServer(Call call, QObject* parent = nullptr);
    ~LinkServer() override;

    bool listen(QString* error);
    // Stops listening and drops every client.
    void close();
    bool listening() const { return server_.isListening(); }
    // The names of the agents connected.
    QStringList clients() const;

signals:
    void clientsChanged();

private:
    struct Client {
        int id = 0;
        QString name;  // empty until its first line
        QByteArray in;
        quint64 turn = 0;  // when it was last read
    };
    void accept();
    void readNext();
    void read(QLocalSocket* socket);
    void drop(QLocalSocket* socket);

    Call call_;
    std::unique_ptr<QLockFile> lock_;  // one window takes agents at a time
    QLocalServer server_;
    QHash<QLocalSocket*, Client> clients_;
    int lastId_ = 0;
    quint64 turns_ = 0;
    QTimer next_;
};

// The command's side: connects when first called, and again after the editor
// has gone and come back.
class LinkClient {
public:
    LinkClient();
    ~LinkClient();
    void setName(const QString& agent) { name_ = agent; }
    // The editor's answer, or a tool error saying why there is none.
    QJsonObject call(const QString& tool, const QJsonObject& arguments);

private:
    std::string connect();  // empty, or why not
    std::unique_ptr<QLocalSocket> socket_;
    QString name_;
};

} // namespace bwmcp
