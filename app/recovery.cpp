#include "recovery.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>
#include <cstdlib>
#include <exception>

namespace bw::recovery {

namespace {

std::chrono::milliseconds& intervalSetting() {
    static std::chrono::milliseconds ms = kInterval;
    return ms;
}

QString& directorySetting() {
    static QString dir;
    return dir;
}

QString pathFor(const QString& id, const char* suffix) {
    return QDir(directory()).filePath(id + QLatin1String(suffix));
}

// A lock only a dead owner's lock gives way to: with a stale time a running
// window's lock older than it would count as stale too.
std::unique_ptr<QLockFile> lockFor(const QString& id) {
    auto lock = std::make_unique<QLockFile>(pathFor(id, ".lock"));
    lock->setStaleLockTime(0);
    return lock;
}

// Takes `lock` when no running process holds it. With no stale time Qt
// judges the owner by the pid in the file alone, and a Flatpak's next launch
// runs in a pid namespace of its own with the dead owner's pid, so a lock
// tryLock refuses is asked again by the OS lock its owner holds while it
// lives (an flock, or on Windows an open handle that refuses deletion):
// removeStaleLockFile() deletes the file only when that is free.
bool take(QLockFile& lock) { return lock.tryLock(0) || (lock.removeStaleLockFile() && lock.tryLock(0)); }

// How old a sidecar or lock file left without its copy must be before it is
// deleted: a window takes its lock and writes the first sidecar and copy
// within moments, so only a crash leaves one this old.
constexpr qint64 kLeftoverAgeMs = 60'000;

QString formName(FileForm form) {
    switch (form) {
    case FileForm::Ansi:
        return QStringLiteral("ansi");
    case FileForm::ProjectZip:
        return QStringLiteral("bwp");
    case FileForm::ProjectDirectory:
        return QStringLiteral("directory");
    }
    return QStringLiteral("bwp");
}

FileForm formFromName(const QString& name) {
    if (name == QLatin1String("ansi"))
        return FileForm::Ansi;
    if (name == QLatin1String("directory"))
        return FileForm::ProjectDirectory;
    return FileForm::ProjectZip;
}

bool writeWhole(const QString& path, const QByteArray& bytes, QString* error) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit()) {
        *error = f.errorString();
        return false;
    }
    return true;
}

} // namespace

std::chrono::milliseconds interval() { return intervalSetting(); }
void setInterval(std::chrono::milliseconds ms) { intervalSetting() = ms; }

QString directory() {
    if (!directorySetting().isEmpty())
        return directorySetting();
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("recovery"));
}

void setDirectory(const QString& dir) { directorySetting() = dir; }

Stamp stampOf(const QString& path) {
    const QFileInfo fi(path);
    if (!fi.exists())
        return {};
    return {true, fi.lastModified().toMSecsSinceEpoch(), fi.isDir() ? qint64(-1) : fi.size()};
}

Copy::~Copy() = default;  // the lock's destructor releases it and leaves the copy

bool Copy::write(const project::Project& project, const QString& path, FileForm form, QString* error) {
    QByteArray bytes;
    try {
        const std::string zip = project::zipBytes(project);
        bytes = QByteArray(zip.data(), static_cast<qsizetype>(zip.size()));
    } catch (const std::exception& e) {
        *error = QString::fromUtf8(e.what());
        return false;
    }
    if (!QDir().mkpath(directory())) {
        *error = QObject::tr("%1 can't be made").arg(QDir::toNativeSeparators(directory()));
        return false;
    }
    const bool first = id_.isEmpty() || !QFile::exists(pathFor(id_, ".json"));
    if (id_.isEmpty()) {
        const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        auto lock = lockFor(id);
        if (!lock->tryLock(0)) {
            *error = QObject::tr("its lock file can't be made");
            return false;
        }
        id_ = id;
        lock_ = std::move(lock);
    }
    // The original as it was near when the document first left it, kept
    // while the document's path stays the same.
    if (stampPath_ != path) {
        stampPath_ = path;
        stamp_ = path.isEmpty() ? Stamp{} : stampOf(path);
    }
    QJsonObject side;
    side[QStringLiteral("path")] = path;
    side[QStringLiteral("form")] = formName(form);
    side[QStringLiteral("written")] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    if (!path.isEmpty()) {
        QJsonObject original;
        original[QStringLiteral("exists")] = stamp_.exists;
        original[QStringLiteral("modified")] = double(stamp_.modifiedMs);
        original[QStringLiteral("size")] = double(stamp_.size);
        side[QStringLiteral("original")] = original;
    }
    const QByteArray sideBytes = QJsonDocument(side).toJson();
    // A copy never stands without its sidecar: the first sidecar goes before
    // the first copy (a crash between them leaves a sidecar alone, which
    // orphans() sweeps, not a copy restored as untitled), each later one
    // after its copy, so a crash between leaves the new copy with the last
    // sidecar.
    if (first)
        return writeWhole(pathFor(id_, ".json"), sideBytes, error) && writeWhole(pathFor(id_, ".bwp"), bytes, error);
    return writeWhole(pathFor(id_, ".bwp"), bytes, error) && writeWhole(pathFor(id_, ".json"), sideBytes, error);
}

void Copy::fileWritten(const QString& path) {
    if (path == stampPath_)
        stampPath_.clear();
}

void Copy::keepStamp(const QString& path, const Stamp& stamp) {
    stampPath_ = path;
    stamp_ = stamp;
}

void Copy::remove() {
    stampPath_.clear();
    if (id_.isEmpty())
        return;
    QFile::remove(pathFor(id_, ".bwp"));
    QFile::remove(pathFor(id_, ".json"));
    lock_.reset();
    id_.clear();
}

QString Copy::file() const { return id_.isEmpty() ? QString() : pathFor(id_, ".bwp"); }

std::vector<Orphan> orphans() {
    static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9-]+$"));
    std::vector<Orphan> found;
    const QDir dir(directory());
    // Sidecars and locks with no copy, from a crash before a window's first
    // copy or between a removal's deletions: deleted once unheld and old.
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QFileInfoList others = dir.entryInfoList({QStringLiteral("*.json"), QStringLiteral("*.lock")},
                                                   QDir::Files | QDir::Hidden, QDir::Name);
    for (const QFileInfo& fi : others) {
        const QString id = fi.completeBaseName();
        if (!idPattern.match(id).hasMatch() || QFile::exists(pathFor(id, ".bwp")))
            continue;
        if (!QFile::exists(fi.absoluteFilePath()) || std::abs(fi.lastModified().msecsTo(now)) < kLeftoverAgeMs)
            continue;  // gone with its pair already, or maybe a window's first moments
        std::unique_ptr<QLockFile> lock = lockFor(id);
        if (!take(*lock) || QFile::exists(pathFor(id, ".bwp")))
            continue;  // its window is running
        QFile::remove(pathFor(id, ".json"));
        lock->unlock();  // and deletes the lock file
    }
    const QFileInfoList copies = dir.entryInfoList({QStringLiteral("*.bwp")}, QDir::Files | QDir::Hidden, QDir::Name);
    for (const QFileInfo& fi : copies) {
        const QString id = fi.completeBaseName();
        if (!idPattern.match(id).hasMatch())
            continue;
        std::shared_ptr<QLockFile> lock = lockFor(id);
        if (!take(*lock))
            continue;  // its window is running
        Orphan o;
        o.id = id;
        o.file = fi.absoluteFilePath();
        o.written = fi.lastModified();
        QFile side(pathFor(id, ".json"));
        if (side.open(QIODevice::ReadOnly)) {
            const QJsonObject obj = QJsonDocument::fromJson(side.read(64 * 1024)).object();
            o.originalPath = obj.value(QStringLiteral("path")).toString();
            o.form = formFromName(obj.value(QStringLiteral("form")).toString());
            const QDateTime t = QDateTime::fromString(obj.value(QStringLiteral("written")).toString(), Qt::ISODateWithMs);
            if (t.isValid())
                o.written = t.toLocalTime();
            const QJsonValue original = obj.value(QStringLiteral("original"));
            if (original.isObject() && !o.originalPath.isEmpty()) {
                const QJsonObject st = original.toObject();
                o.originalStamp = Stamp{st.value(QStringLiteral("exists")).toBool(),
                                        qint64(st.value(QStringLiteral("modified")).toDouble()),
                                        qint64(st.value(QStringLiteral("size")).toDouble(-1))};
            }
        }
        if (o.originalPath.isEmpty() && o.form == FileForm::ProjectDirectory)
            o.form = FileForm::ProjectZip;
        o.lock = std::move(lock);
        found.push_back(std::move(o));
    }
    std::stable_sort(found.begin(), found.end(), [](const Orphan& a, const Orphan& b) { return a.written > b.written; });
    return found;
}

void discard(Orphan& orphan) {
    QFile::remove(orphan.file);
    QFile::remove(pathFor(orphan.id, ".json"));
    if (orphan.lock)
        orphan.lock->unlock();
    orphan.lock.reset();
}

} // namespace bw::recovery
