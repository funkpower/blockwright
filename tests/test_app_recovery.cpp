// Autosave and crash recovery (PLAN §11, Autosave and recovery; #708): the
// recovery copy a window keeps while its document has unsaved changes, its
// removal on save and close, and the offer at launch to restore the copies a
// window that is gone left behind.

#include "document.h"
#include "main_window.h"
#include "recovery.h"
#include "screenshot.h"

#include "blockwright/composite.h"
#include "blockwright/project.h"

#include "util.h"

#include <catch2/catch_test_macros.hpp>

#include <QAbstractButton>
#include <QApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMessageBox>
#include <QPointer>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <filesystem>
#include <functional>
#include <memory>

using namespace bw;
namespace fs = std::filesystem;

namespace {

fs::path fpath(const QString& p) { return fs::path(QFile::encodeName(p).toStdString()); }

// A scratch recovery directory and a short interval for one test, the
// run's own put back after it.
struct ScratchRecovery {
    QTemporaryDir tmp;
    QString dir = tmp.filePath(QStringLiteral("recovery"));
    QString before = recovery::directory();
    ScratchRecovery() {
        REQUIRE(tmp.isValid());
        recovery::setDirectory(dir);
        recovery::setInterval(std::chrono::milliseconds(20));
    }
    ~ScratchRecovery() {
        recovery::setDirectory(before);
        recovery::setInterval(recovery::kInterval);
    }
    QStringList entries(const QString& pattern) const {
        return QDir(dir).entryList({pattern}, QDir::Files | QDir::Hidden, QDir::Name);
    }
};

bool waitFor(const std::function<bool()>& done, int ms = 5000) {
    QDeadlineTimer deadline(ms);
    while (!done()) {
        if (deadline.hasExpired())
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    return true;
}

// Runs the event loop for `ms`, so a timer due in that time fires.
void spin(int ms) {
    QDeadlineTimer deadline(ms);
    while (!deadline.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(2);
    }
}

void drawAt(MainWindow& w, int x, int y, char32_t ch) {
    CellEdit e;
    e.changes.push_back({x, y, w.document()->layerCanvas().at(x, y), Cell{ch}});
    REQUIRE(w.document()->edit(e));
}

QString writeTux(const QString& path) {
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    const std::string bytes = bwtest::readFile(bwtest::dataDir() / "golden" / "tux.ans");
    REQUIRE(f.write(bytes.data(), qint64(bytes.size())) == qint64(bytes.size()));
    return path;
}

QJsonObject sidecar(const QString& copy) {
    QFile f(QFileInfo(copy).path() + QLatin1Char('/') + QFileInfo(copy).completeBaseName() + QStringLiteral(".json"));
    REQUIRE(f.open(QIODevice::ReadOnly));
    return QJsonDocument::fromJson(f.readAll()).object();
}

// Clicks the recovery box's button named `name` when the box comes up;
// `shown` counts the boxes.
void answerRecovery(QObject* context, const char* name, int* shown) {
    QTimer::singleShot(0, context, [=] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box || box->objectName() != QLatin1String("recoveryBox"))
            return;
        ++*shown;
        auto* b = box->findChild<QAbstractButton*>(QString::fromLatin1(name));
        REQUIRE(b);
        b->click();
    });
}

// Answers the next message box (not the recovery box) with `button`;
// `text` gets its text.
void answerBox(QObject* context, QMessageBox::StandardButton button, QString* text) {
    QTimer::singleShot(0, context, [=] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box || box->objectName() == QLatin1String("recoveryBox"))
            return;
        // a box with a heading (macOS) carries the message as its informative text
        *text = box->text() + QLatin1Char('\n') + box->informativeText();
        QAbstractButton* b = box->button(button);
        REQUIRE(b);
        b->click();
    });
}

// A file at `path` holding `bytes`, its modification time `age` ms ago.
void writeAged(const QString& path, const QByteArray& bytes, qint64 age) {
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    REQUIRE(f.write(bytes) == bytes.size());
    REQUIRE(f.flush());  // so closing it writes nothing after the time is set
    REQUIRE(f.setFileTime(QDateTime::currentDateTimeUtc().addMSecs(-age), QFileDevice::FileModificationTime));
}

} // namespace

TEST_CASE("a recovery copy is written after an edit and the interval, and goes on save", "[app][recovery]") {
    ScratchRecovery r;
    QTemporaryDir files;
    const QString tux = writeTux(files.filePath(QStringLiteral("tux.ans")));
    const QByteArray original = [&] {
        QFile f(tux);
        REQUIRE(f.open(QIODevice::ReadOnly));
        return f.readAll();
    }();
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(tux, &error));
    // an unmodified document has none, however long it waits
    spin(100);
    CHECK(r.entries(QStringLiteral("*.bwp")).isEmpty());

    drawAt(w, 0, 0, U'#');
    REQUIRE(waitFor([&] { return !w.recoveryFile().isEmpty() && QFileInfo::exists(w.recoveryFile()); }));
    const QString copy = w.recoveryFile();
    CHECK(QFileInfo(copy).path() == QFileInfo(r.dir).absoluteFilePath());
    CHECK(r.entries(QStringLiteral("*.bwp")).size() == 1);
    CHECK(r.entries(QStringLiteral("*.lock")).size() == 1);
    // the copy is the document as a project; the user's file is untouched
    project::Project p = project::read(fpath(copy));
    CHECK(composite(p.layers, {p.ice, Cell{}}) == w.document()->canvas());
    CHECK(p.layers.width() == w.document()->canvas().width());
    {
        QFile f(tux);
        REQUIRE(f.open(QIODevice::ReadOnly));
        CHECK(f.readAll() == original);
    }
    QJsonObject side = sidecar(copy);
    CHECK(side.value(QStringLiteral("path")).toString() == w.document()->path());
    CHECK(side.value(QStringLiteral("form")).toString() == QStringLiteral("ansi"));
    const QString written = side.value(QStringLiteral("written")).toString();
    CHECK(QDateTime::fromString(written, Qt::ISODateWithMs).isValid());

    // no change, no write
    spin(150);
    CHECK(sidecar(copy).value(QStringLiteral("written")).toString() == written);

    // a further change is written over the same copy
    drawAt(w, 1, 0, U'@');
    REQUIRE(waitFor([&] { return sidecar(copy).value(QStringLiteral("written")).toString() != written; }));
    p = project::read(fpath(copy));
    CHECK(composite(p.layers, {p.ice, Cell{}}).at(1, 0).ch == U'@');
    CHECK(w.recoveryFile() == copy);

    // saved whole, the copy, its sidecar and its lock go
    REQUIRE(w.saveFile(tux, &error));
    REQUIRE_FALSE(w.document()->isModified());
    CHECK(w.recoveryFile().isEmpty());
    CHECK(r.entries(QStringLiteral("*")).isEmpty());
    spin(100);
    CHECK(r.entries(QStringLiteral("*")).isEmpty());
}

TEST_CASE("undoing back to the saved state removes the recovery copy", "[app][recovery]") {
    ScratchRecovery r;
    MainWindow w;
    drawAt(w, 2, 2, U'x');
    REQUIRE(waitFor([&] { return !r.entries(QStringLiteral("*.bwp")).isEmpty(); }));
    w.document()->undoStack()->undo();
    REQUIRE_FALSE(w.document()->isModified());
    CHECK(r.entries(QStringLiteral("*")).isEmpty());
}

TEST_CASE("closing the window removes its recovery copy", "[app][recovery]") {
    ScratchRecovery r;
    MainWindow w;
    w.show();
    drawAt(w, 0, 0, U'#');
    REQUIRE(waitFor([&] { return !r.entries(QStringLiteral("*.bwp")).isEmpty(); }));
    // Discard at the unsaved-changes question
    QTimer::singleShot(0, &w, [] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
            box->button(QMessageBox::Discard)->click();
    });
    CHECK(w.close());
    CHECK(r.entries(QStringLiteral("*")).isEmpty());
}

TEST_CASE("a write that fails leaves editing alone and says so in the status bar", "[app][recovery]") {
    ScratchRecovery r;
    // a file where the directory would go
    {
        QFile f(r.dir);
        REQUIRE(f.open(QIODevice::WriteOnly));
    }
    MainWindow w;
    drawAt(w, 0, 0, U'#');
    REQUIRE(waitFor([&] { return w.statusBar()->currentMessage().startsWith(QStringLiteral("Could not write the recovery copy")); }));
    CHECK(w.recoveryFile().isEmpty());
    // editing goes on
    drawAt(w, 1, 0, U'@');
    CHECK(w.document()->canvas().at(1, 0).ch == U'@');
}

TEST_CASE("a recovery copy a window left is restored unsaved, its save target the original", "[app][recovery]") {
    ScratchRecovery r;
    QTemporaryDir files;
    const QString path = files.filePath(QStringLiteral("piece.bwp"));
    project::Project expected;
    {
        // the window that "crashes": its destruction releases the lock and
        // leaves the copy, as a crash does
        MainWindow a;
        drawAt(a, 0, 0, U'A');
        QString error;
        REQUIRE(a.saveFile(path, &error));
        drawAt(a, 3, 1, U'Z');
        REQUIRE(a.document()->setIrcBudget({"custom", 300}));
        REQUIRE(waitFor([&] {
            if (a.recoveryFile().isEmpty())
                return false;
            const project::Project p = project::read(fpath(a.recoveryFile()));
            return p.ircBudget.bytes == 300;
        }));
        expected = a.document()->project();
    }
    REQUIRE(r.entries(QStringLiteral("*.bwp")).size() == 1);
    REQUIRE(r.entries(QStringLiteral("*.lock")).empty());

    MainWindow b;
    int shown = 0;
    answerRecovery(&b, "restore", &shown);
    REQUIRE(b.offerRecovery());
    CHECK(shown == 1);
    Document* doc = b.document();
    CHECK(doc->isModified());
    CHECK(QFileInfo(doc->path()) == QFileInfo(path));
    CHECK(doc->form() == FileForm::ProjectZip);
    CHECK(b.windowTitle().startsWith(QStringLiteral("piece.bwp")));
    CHECK(doc->canvas().at(3, 1).ch == U'Z');
    CHECK(doc->extras().ircBudget == expected.ircBudget);
    CHECK(composite(doc->project().layers, {expected.ice, Cell{}}) == composite(expected.layers, {expected.ice, Cell{}}));
    // the orphan went once b's own copy held the work
    REQUIRE(!b.recoveryFile().isEmpty());
    CHECK(r.entries(QStringLiteral("*.bwp")) == QStringList{QFileInfo(b.recoveryFile()).fileName()});
    CHECK(recovery::orphans().empty());

    // Save writes the original, and the copy goes
    QString error;
    REQUIRE(b.saveFile(doc->path(), &error));
    CHECK(project::read(fpath(path)).ircBudget.bytes == 300);
    CHECK(r.entries(QStringLiteral("*")).isEmpty());
}

TEST_CASE("an untitled document's copy restores untitled", "[app][recovery]") {
    ScratchRecovery r;
    {
        MainWindow a;
        drawAt(a, 5, 5, U'u');
        REQUIRE(waitFor([&] { return !a.recoveryFile().isEmpty(); }));
    }
    std::vector<recovery::Orphan> found = recovery::orphans();
    REQUIRE(found.size() == 1);
    CHECK(found[0].originalPath.isEmpty());
    MainWindow b;
    QString error;
    REQUIRE(b.restoreRecovery(found[0], &error));
    CHECK(b.document()->path().isEmpty());
    CHECK(b.document()->isModified());
    CHECK(b.document()->canvas().at(5, 5).ch == U'u');
}

TEST_CASE("Discard deletes a copy and Not Now keeps it", "[app][recovery]") {
    ScratchRecovery r;
    {
        MainWindow a;
        drawAt(a, 0, 0, U'#');
        REQUIRE(waitFor([&] { return !a.recoveryFile().isEmpty(); }));
    }
    MainWindow b;
    int shown = 0;
    answerRecovery(&b, "notNow", &shown);
    CHECK_FALSE(b.offerRecovery());
    CHECK(shown == 1);
    CHECK_FALSE(b.document()->isModified());
    CHECK(r.entries(QStringLiteral("*.bwp")).size() == 1);
    CHECK(r.entries(QStringLiteral("*.lock")).empty());

    answerRecovery(&b, "discard", &shown);
    CHECK_FALSE(b.offerRecovery());
    CHECK(shown == 2);
    CHECK(r.entries(QStringLiteral("*")).isEmpty());
}

TEST_CASE("a copy whose window is still running isn't offered", "[app][recovery]") {
    ScratchRecovery r;
    auto a = std::make_unique<MainWindow>();
    drawAt(*a, 0, 0, U'#');
    REQUIRE(waitFor([&] { return !a->recoveryFile().isEmpty(); }));
    CHECK(recovery::orphans().empty());
    MainWindow b;
    int shown = 0;
    answerRecovery(&b, "discard", &shown);
    CHECK_FALSE(b.offerRecovery());
    spin(20);
    CHECK(shown == 0);
    CHECK(QFileInfo::exists(a->recoveryFile()));
    // gone, its copy is offered
    a.reset();
    CHECK(recovery::orphans().size() == 1);
}

TEST_CASE("a copy whose owner died with its lock file still there is offered", "[app][recovery]") {
    ScratchRecovery r;
    QString lockPath;
    QByteArray lockBytes;
    {
        MainWindow a;
        drawAt(a, 0, 0, U'#');
        REQUIRE(waitFor([&] { return !a.recoveryFile().isEmpty(); }));
        const QFileInfo copy(a.recoveryFile());
        lockPath = copy.path() + QLatin1Char('/') + copy.completeBaseName() + QStringLiteral(".lock");
        QFile f(lockPath);
        REQUIRE(f.open(QIODevice::ReadOnly));
        lockBytes = f.readAll();
    }
    // the lock file as a crash leaves it: this host, a process no longer
    // running
    REQUIRE(!QFileInfo::exists(lockPath));
    QByteArray dead = lockBytes.mid(lockBytes.indexOf('\n'));
    dead.prepend("2147483646");
    {
        QFile f(lockPath);
        REQUIRE(f.open(QIODevice::WriteOnly));
        REQUIRE(f.write(dead) == dead.size());
    }
    std::vector<recovery::Orphan> found = recovery::orphans();
    REQUIRE(found.size() == 1);
    // and while this process holds it, nobody else takes it
    QLockFile other(lockPath);
    other.setStaleLockTime(0);
    CHECK_FALSE(other.tryLock(0));
}

TEST_CASE("the recovery copies live under the app's data directory", "[app][recovery]") {
    const QString before = recovery::directory();
    recovery::setDirectory(QString());
    const QString dir = recovery::directory();
    recovery::setDirectory(before);
    CHECK(dir == QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("recovery")));
}

TEST_CASE("a dead owner's lock naming this process's own pid (a Flatpak's pid namespace) is offered", "[app][recovery]") {
    ScratchRecovery r;
    QString lockPath;
    QByteArray lockBytes;
    {
        MainWindow a;
        drawAt(a, 0, 0, U'#');
        REQUIRE(waitFor([&] { return !a.recoveryFile().isEmpty(); }));
        const QFileInfo copy(a.recoveryFile());
        lockPath = copy.path() + QLatin1Char('/') + copy.completeBaseName() + QStringLiteral(".lock");
        QFile f(lockPath);
        REQUIRE(f.open(QIODevice::ReadOnly));
        lockBytes = f.readAll();
    }
    REQUIRE(lockBytes.startsWith(QByteArray::number(QCoreApplication::applicationPid())));
    {
        QFile f(lockPath);  // the lock file as the crash left it
        REQUIRE(f.open(QIODevice::WriteOnly));
        REQUIRE(f.write(lockBytes) == lockBytes.size());
    }
    CHECK(recovery::orphans().size() == 1);
}

TEST_CASE("a sidecar or lock left without its copy is never offered and is swept once unheld and old", "[app][recovery]") {
    ScratchRecovery r;
    REQUIRE(QDir().mkpath(r.dir));
    const QString old = QStringLiteral("00000000-0000-0000-0000-00000000000a");
    const QString young = QStringLiteral("00000000-0000-0000-0000-00000000000b");
    const QString held = QStringLiteral("00000000-0000-0000-0000-00000000000c");
    const QString lockOnly = QStringLiteral("00000000-0000-0000-0000-00000000000d");
    const QByteArray side = R"({"path":"","form":"bwp","written":"2026-01-01T00:00:00.000Z"})";
    const auto in = [&](const QString& id, const char* suffix) { return QDir(r.dir).filePath(id + QLatin1String(suffix)); };
    // a crash before a window's first copy: the sidecar alone, its lock
    // file left by the dead owner (another pid on this host)
    writeAged(in(old, ".json"), side, 10 * 60'000);
    writeAged(in(old, ".lock"), "2147483646\nblockwright\nhost\n", 10 * 60'000);
    // one written moments ago: maybe a window starting
    writeAged(in(young, ".json"), side, 0);
    // one whose window is running
    writeAged(in(held, ".json"), side, 10 * 60'000);
    QLockFile holder(in(held, ".lock"));
    holder.setStaleLockTime(0);
    REQUIRE(holder.tryLock(0));
    // a lock file only, from a crash between taking it and the first sidecar
    writeAged(in(lockOnly, ".lock"), "2147483646\nblockwright\nhost\n", 10 * 60'000);

    CHECK(recovery::orphans().empty());
    INFO(r.entries(QStringLiteral("*")).join(QLatin1Char(' ')).toStdString());
    CHECK(r.entries(QStringLiteral("*")) ==
          QStringList({young + QStringLiteral(".json"), held + QStringLiteral(".json"), held + QStringLiteral(".lock")}));
    holder.unlock();
}

TEST_CASE("saving a restored document over an original changed since the copy asks first", "[app][recovery]") {
    ScratchRecovery r;
    QTemporaryDir files;
    const QString path = writeTux(files.filePath(QStringLiteral("tux.ans")));
    {
        MainWindow a;
        QString error;
        REQUIRE(a.openFile(path, &error));
        drawAt(a, 0, 0, U'#');
        REQUIRE(waitFor([&] { return !a.recoveryFile().isEmpty(); }));
        CHECK(sidecar(a.recoveryFile()).value(QStringLiteral("original")).toObject().value(QStringLiteral("exists")).toBool());
    }
    std::vector<recovery::Orphan> found = recovery::orphans();
    REQUIRE(found.size() == 1);
    REQUIRE(found[0].originalStamp);

    SECTION("unchanged: Save writes it without asking") {
        MainWindow b;
        QString error;
        REQUIRE(b.restoreRecovery(found[0], &error));
        QString text;
        answerBox(&b, QMessageBox::Cancel, &text);
        CHECK(b.save());
        CHECK(text.isEmpty());
        CHECK(bwtest::readFile(fpath(path)) != bwtest::readFile(bwtest::dataDir() / "golden" / "tux.ans"));
    }
    SECTION("changed: Save asks, Cancel keeps it and Save writes it") {
        const QByteArray other = "changed elsewhere\r\n";
        writeAged(path, other, 0);
        MainWindow b;
        QString error;
        const recovery::Stamp stamp = *found[0].originalStamp;
        REQUIRE(b.restoreRecovery(found[0], &error));
        // the window's own copy keeps the first copy's stamp, so a second
        // crash still asks
        REQUIRE(!b.recoveryFile().isEmpty());
        const QJsonObject original = sidecar(b.recoveryFile()).value(QStringLiteral("original")).toObject();
        CHECK(qint64(original.value(QStringLiteral("modified")).toDouble()) == stamp.modifiedMs);
        CHECK(qint64(original.value(QStringLiteral("size")).toDouble()) == stamp.size);
        QString text;
        answerBox(&b, QMessageBox::Cancel, &text);
        CHECK_FALSE(b.save());
        CHECK(text.contains(QStringLiteral("has changed since the recovery copy")));
        CHECK(bwtest::readFile(fpath(path)) == other.toStdString());
        CHECK(b.document()->isModified());
        text.clear();
        answerBox(&b, QMessageBox::Save, &text);
        CHECK(b.save());
        CHECK_FALSE(text.isEmpty());
        CHECK(bwtest::readFile(fpath(path)) != other.toStdString());
        // saved once over it, the next save doesn't ask again
        drawAt(b, 1, 0, U'@');
        text.clear();
        answerBox(&b, QMessageBox::Cancel, &text);
        CHECK(b.save());
        CHECK(text.isEmpty());
    }
}

TEST_CASE("a screenshot run's window keeps its recovery copies out of the user's folder", "[app][recovery]") {
    const QString before = recovery::directory();
    {
        const screenshot::Scratch scratch;
        REQUIRE(scratch.error().empty());
        CHECK(recovery::directory() != before);
        CHECK(QFileInfo(recovery::directory()).isDir());
    }
    CHECK(recovery::directory() == before);
}
