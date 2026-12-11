#pragma once
// Crash recovery (PLAN §11, Autosave and recovery; #708): while a document
// has unsaved changes the window keeps a recovery copy of it, never the
// user's own file. A copy is the whole document as a .bwp project, written
// whole (a temporary file renamed over it), with a JSON sidecar naming the
// file it was opened from or saved to (none for an untitled document), that
// file's form and when the copy was written. Each running window holds a
// lock file per copy, so a copy whose window is still running is never
// offered to another; at launch the copies whose owner is gone are offered
// to restore. QtCore only.
//
// In directory(): <id>.bwp (the copy), <id>.json (the sidecar) and
// <id>.lock (the owner's QLockFile).

#include "document.h"

#include "blockwright/project.h"

#include <QDateTime>
#include <QLockFile>
#include <QString>

#include <chrono>
#include <memory>
#include <optional>
#include <vector>

namespace bw::recovery {

// How long after the first change since the last copy the next one is
// written (kInterval), and a test's switch for it.
inline constexpr std::chrono::milliseconds kInterval{60'000};
std::chrono::milliseconds interval();
void setInterval(std::chrono::milliseconds ms);

// Where the copies go: recovery/ in QStandardPaths::AppDataLocation, or the
// directory a test set (setDirectory; empty goes back to the default).
QString directory();
void setDirectory(const QString& dir);

// What a file was when a copy first named it: whether it existed, its
// modification time and its size (-1 for a folder). A save over the
// original after a restore asks first when the file is no longer so.
struct Stamp {
    bool exists = false;
    qint64 modifiedMs = 0;  // since the epoch
    qint64 size = -1;
    bool operator==(const Stamp&) const = default;
};
Stamp stampOf(const QString& path);

// One window's copy. Written on demand, under an id (and its lock) taken at
// the first write and held until remove() or destruction. Destruction
// releases the lock and leaves the copy, as a crash would: only remove()
// deletes it.
class Copy {
public:
    Copy() = default;
    ~Copy();
    Copy(const Copy&) = delete;
    Copy& operator=(const Copy&) = delete;

    // Writes `project` as the copy, with `path` and `form` (the document's
    // file and form), the time and the stamp of `path` taken at the first
    // write naming it (since the last remove() or save to it) in the sidecar. False and `error` when the
    // directory, the lock or a file can't be made; the copy written before
    // (if any) is then as it was.
    bool write(const project::Project& project, const QString& path, FileForm form, QString* error);
    // A save wrote `path`: when it is the file the copy names, the next
    // write() stamps it again, so the window's own save never reads as a
    // change made elsewhere.
    void fileWritten(const QString& path);
    // The stamp the sidecar gives `path` until it is saved to: a restored
    // copy's, so a second crash still knows the original as the first copy
    // found it.
    void keepStamp(const QString& path, const Stamp& stamp);
    // Deletes the copy and its sidecar and releases the lock. The next
    // write() takes a new id.
    void remove();
    // The copy's .bwp, empty before the first write and after remove().
    QString file() const;

private:
    QString id_;
    std::unique_ptr<QLockFile> lock_;
    QString stampPath_;
    Stamp stamp_;
};

// A copy found at launch whose owner has gone, locked by this process until
// it is discarded or released (the last Orphan sharing the lock dropped).
struct Orphan {
    QString id;
    QString file;          // the .bwp
    QString originalPath;  // empty: an untitled document
    FileForm form = FileForm::ProjectZip;
    QDateTime written;     // local time; the copy's modification time without a sidecar
    std::optional<Stamp> originalStamp;  // none without a sidecar or an original
    std::shared_ptr<QLockFile> lock;
};

// The copies in directory() that no running process holds, newest first.
// Each is locked for this process: a second window starting meanwhile sees
// none of them. A sidecar or lock file left without its copy (a crash
// before the first copy or inside a removal), unheld and at least a minute
// old, is deleted on the way.
std::vector<Orphan> orphans();
// Deletes the orphan's copy and sidecar and releases its lock.
void discard(Orphan& orphan);

} // namespace bw::recovery
