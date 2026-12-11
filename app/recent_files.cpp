#include "recent_files.h"

#include "settings.h"

#include <QDir>
#include <QFileInfo>

namespace bw {

namespace {

const QString kKey = QStringLiteral("recent/files");

QString normalized(const QString& path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()); }

// What entries are compared by: the canonical path when the file exists
// (links resolved), else the absolute path.
QString key(const QString& path) {
    const QFileInfo fi(path);
    const QString c = fi.canonicalFilePath();
    return c.isEmpty() ? QDir::cleanPath(fi.absoluteFilePath()) : c;
}

void store(const QStringList& list) { appSettings()->setValue(kKey, list); }

} // namespace

QStringList recentFiles() {
    QStringList out;
    for (const QString& p : appSettings()->value(kKey).toStringList())
        if (!p.isEmpty() && !out.contains(p) && out.size() < kRecentLimit)
            out << p;
    return out;
}

void addRecentFile(const QString& path) {
    if (path.isEmpty())
        return;
    const QString p = normalized(path);
    QStringList list = recentFiles();
    const QString k = key(p);
    list.removeIf([&](const QString& e) { return key(e) == k; });
    list.prepend(p);
    while (list.size() > kRecentLimit)
        list.removeLast();
    store(list);
}

void removeRecentFile(const QString& path) {
    QStringList list = recentFiles();
    const QString k = key(path);
    if (list.removeIf([&](const QString& e) { return key(e) == k; }))
        store(list);
}

} // namespace bw
