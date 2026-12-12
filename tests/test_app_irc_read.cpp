// File > Open on IRC text (.txt, irc_read.h): an untitled document under the
// IRC target, UTF-8, its cells as the reader reads them and its losses in
// the status bar, through openFile and through the Open dialog's filter.

#include "util.h"

#include "document.h"
#include "main_window.h"
#include "recent_files.h"
#include "scratch_settings.h"
#include "settings.h"

#include "blockwright/irc.h"
#include "blockwright/palette.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLineEdit>
#include <QMenu>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>

#include <string>

using namespace bw;

namespace {

QAction* act(MainWindow& w, const char* name) {
    auto* a = w.findChild<QAction*>(QString::fromLatin1(name));
    REQUIRE(a);
    return a;
}

// File > Reopen with Encoding: the menu is what greys out
QMenu* reopenMenu(MainWindow& w) {
    auto* m = w.findChild<QMenu*>(QStringLiteral("reopenWithEncoding"));
    REQUIRE(m);
    return m;
}

bool fileDialogsAllowed() {
    // A QFileDialog writes Qt's own settings when it is destroyed. Only where
    // they are in the scratch directory may this test build one.
    return bwtest::qtSettingsInScratch(QFileInfo(bwtest::scratchSettingsFile()).absolutePath());
}

Color rgbOf(std::uint8_t mirc) {
    const std::uint32_t v = irc::kMircRgb[mirc];
    return Color::fromRgb(Rgb{std::uint8_t(v >> 16), std::uint8_t(v >> 8), std::uint8_t(v)});
}

// A copy of tests/data/irc-read/mixed.txt in `dir`.
QString writeTxt(const QTemporaryDir& dir, const char* name, const std::string& bytes) {
    const QString path = dir.filePath(QString::fromLatin1(name));
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(bytes.data(), qint64(bytes.size()));
    return path;
}

QString mixedCopy(const QTemporaryDir& dir, std::string* bytes) {
    const QString path = dir.filePath(QStringLiteral("mixed.txt"));
    *bytes = bwtest::readFile(bwtest::dataDir() / "irc-read" / "mixed.txt");
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(bytes->data(), qint64(bytes->size()));
    return path;
}

std::string readAll(const QString& path) {
    QFile f(path);
    REQUIRE(f.open(QIODevice::ReadOnly));
    return f.readAll().toStdString();
}

// mixed.txt as read: "Hi!" in light red on blue and white on black, then a
// bold X in mIRC 52 on 77, " ok" in the client's colours and a reversed "!".
void checkMixed(MainWindow& w, const QString& path, const std::string& bytes) {
    const Document& doc = *w.document();
    CHECK(doc.target() == Target::Irc);
    CHECK(doc.textEncoding() == TextEncoding::Utf8);
    CHECK(doc.path().isEmpty());  // Save asks where: the .txt is never written over
    CHECK(doc.form() == FileForm::ProjectZip);
    CHECK_FALSE(doc.isModified());
    const Canvas& c = doc.canvas();
    REQUIRE(c.width() == 5);
    REQUIRE(c.height() == 2);
    CHECK(c.at(0, 0).ch == Glyph(U'H'));
    CHECK(c.at(0, 0).fg == Color::indexed(LightRed));
    CHECK(c.at(0, 0).bg == Color::indexed(Blue));
    CHECK(c.at(2, 0).fg == Color::indexed(White));
    CHECK(c.at(2, 0).bg == Color::indexed(Black));
    CHECK(c.at(0, 1).ch == Glyph(U'X'));
    CHECK(c.at(0, 1).fg == rgbOf(52));
    CHECK(c.at(0, 1).bg == rgbOf(77));
    CHECK(c.at(0, 1).attrs == attr::Bold);
    CHECK(c.at(2, 1).ch == Glyph(U'o'));
    CHECK(c.at(2, 1).attrs == 0);
    CHECK(c.at(4, 1).ch == Glyph(U'!'));
    CHECK(c.at(4, 1).fg == Color::indexed(Black));
    CHECK(c.at(4, 1).bg == Color::indexed(Grey));
    const QString status = w.statusBar()->currentMessage();
    INFO(status.toStdString());
    CHECK(status.startsWith(QStringLiteral("Opened ") + QDir::toNativeSeparators(path)));
    CHECK(status.contains(QStringLiteral("1 reverse code (^V) read as its colours swapped, on line 2")));
    CHECK(readAll(path) == bytes);
}

} // namespace

TEST_CASE("openFile opens a .txt as an untitled IRC document", "[irc][read]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    std::string bytes;
    const QString path = mixedCopy(tmp, &bytes);
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(path, &error));
    checkMixed(w, path, bytes);
}

TEST_CASE("File > Open offers IRC text", "[irc][read]") {
    const QStringList filters = openNameFilters();
    REQUIRE_FALSE(filters.isEmpty());
    CHECK(filters.front().contains(QStringLiteral("*.txt")));
    CHECK(filters.contains(QStringLiteral("IRC text (*.txt *.irc)")));
    CHECK_FALSE(openFilterEncoding(QStringLiteral("IRC text (*.txt *.irc)")).has_value());
    CHECK(openFilterTxt(QStringLiteral("IRC text (*.txt *.irc)")) == TxtAs::Irc);
    CHECK(openFilterTxt(QStringLiteral("ANSI art, CP437 (*.ans)")) == TxtAs::Art);
    CHECK(openFilterTxt(QStringLiteral("ANSI art, UTF-8 (*.ans)")) == TxtAs::Art);
    CHECK(openFilterTxt(QStringLiteral("All files (*)")) == TxtAs::Sniff);
    CHECK(openFilterTxt(filters.front()) == TxtAs::Sniff);
}

TEST_CASE("File > Open's IRC text filter opens a .txt under the IRC target", "[irc][read]") {
    if (!fileDialogsAllowed())
        SKIP("Qt's settings are not in the scratch directory");
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    struct Restore {
        ~Restore() { QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false); }
    } restore;
    appSettings()->remove(QStringLiteral("recent"));
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    std::string bytes;
    const QString path = mixedCopy(tmp, &bytes);

    MainWindow w;
    QStringList offered;
    bool picked = false;
    QTimer timer;
    timer.setInterval(10);
    QObject::connect(&timer, &QTimer::timeout, [&] {
        auto* d = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (!d || picked)
            return;
        picked = true;
        offered = d->nameFilters();
        d->selectNameFilter(QStringLiteral("IRC text (*.txt *.irc)"));
        auto* name = d->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
        REQUIRE(name);
        name->setText(path);
        QMetaObject::invokeMethod(d, "accept");
    });
    timer.start();
    act(w, "open")->trigger();
    timer.stop();
    REQUIRE(picked);
    CHECK(offered.contains(QStringLiteral("IRC text (*.txt *.irc)")));
    checkMixed(w, path, bytes);
    CHECK(recentFiles() == QStringList{QDir::cleanPath(QFileInfo(path).absoluteFilePath())});
}

// A .txt is IRC text only when it holds a mIRC code, no ANSI escape and
// nothing that isn't UTF-8 (PLAN §8, Reading IRC text): scene ANSI, DOS text
// and plain text saved as .txt open as they did before IRC text could be
// read (#563 review).
TEST_CASE("openFile still opens CP437 ANSI art saved as .txt", "[irc][read]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString path = writeTxt(tmp, "logo.txt", "\x1b[1;31m\xdb\xdb\x1b[0m hi\r\n");
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(path, &error));
    const Document& doc = *w.document();
    const Canvas& c = doc.canvas();
    CHECK(c.at(0, 0).ch == Glyph(U'\u2588'));
    CHECK(c.at(0, 0).fg == Color::indexed(LightRed));
    CHECK(c.at(3, 0).ch == Glyph(U'h'));
    CHECK(doc.path() == path);
    CHECK(doc.form() == FileForm::Ansi);
    CHECK(reopenMenu(w)->isEnabled());
}

TEST_CASE("a .txt with no mIRC code opens as an .ans, its TAB to the next stop", "[irc][read]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString path = writeTxt(tmp, "plain.txt", "a\tb\n");
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(path, &error));
    const Document& doc = *w.document();
    const Canvas& c = doc.canvas();
    CHECK(c.at(0, 0).ch == Glyph(U'a'));
    CHECK(c.at(1, 0).ch == Glyph(U' '));
    CHECK(c.at(8, 0).ch == Glyph(U'b'));
    CHECK(doc.path() == path);
    CHECK(doc.form() == FileForm::Ansi);
    CHECK(act(w, "reopenCp437")->isEnabled());
}

TEST_CASE("a CP437 .txt with a heart and blocks and no escape opens as an .ans", "[irc][read]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    // CP437's ♥ is the byte of ^C, and its █ isn't UTF-8
    const QString path = writeTxt(tmp, "love.txt", std::string("\x03\xdb\xdb\x03 love\r\n"));
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(path, &error));
    const Document& doc = *w.document();
    const Canvas& c = doc.canvas();
    CHECK(c.at(0, 0).ch == Glyph(U'\u2665'));
    CHECK(c.at(1, 0).ch == Glyph(U'\u2588'));
    CHECK(c.at(3, 0).ch == Glyph(U'\u2665'));
    CHECK(c.at(5, 0).ch == Glyph(U'l'));
    CHECK(doc.path() == path);
    CHECK(doc.form() == FileForm::Ansi);

    // the IRC text filter still reads it as IRC text
    REQUIRE(w.openFile(path, &error, std::nullopt, TxtAs::Irc));
    CHECK(w.document()->target() == Target::Irc);
    CHECK(w.document()->path().isEmpty());
    CHECK(w.document()->canvas().at(0, 0).ch == Glyph(U'\uFFFD'));
}

TEST_CASE("an encoding chosen in File > Open reads IRC text as an .ans", "[irc][read]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    std::string bytes;
    const QString path = mixedCopy(tmp, &bytes);
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(path, &error, TextEncoding::Cp437));
    const Document& doc = *w.document();
    CHECK(doc.path() == path);
    CHECK(doc.form() == FileForm::Ansi);
    CHECK(doc.textEncoding() == TextEncoding::Cp437);
    // the ^C is a cell, not a colour code
    CHECK(doc.canvas().at(0, 0).ch != Glyph(U'H'));
}

TEST_CASE("the IRC text filter reads a .txt with no mIRC code as IRC text", "[irc][read]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    // a line past 80 columns: an .ans wraps it, IRC text doesn't
    const QString path = writeTxt(tmp, "log.txt", std::string(100, 'a') + "\n");
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(path, &error, std::nullopt, TxtAs::Irc));
    const Document& doc = *w.document();
    CHECK(doc.target() == Target::Irc);
    CHECK(doc.path().isEmpty());
    CHECK(doc.canvas().width() == 100);
    CHECK(doc.canvas().height() == 1);

    REQUIRE(w.openFile(path, &error));
    CHECK(w.document()->path() == path);
    CHECK(w.document()->canvas().height() == 2);
}

TEST_CASE("Reopen with Encoding reads an IRC .txt again as an .ans, and Auto as IRC text", "[irc][read]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    std::string bytes;
    const QString path = mixedCopy(tmp, &bytes);
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(path, &error));
    REQUIRE(w.document()->target() == Target::Irc);
    QMenu* menu = reopenMenu(w);
    CHECK(menu->isEnabled());
    act(w, "reopenCp437")->trigger();
    CHECK(w.document()->path() == path);
    CHECK(w.document()->form() == FileForm::Ansi);
    CHECK(w.document()->textEncoding() == TextEncoding::Cp437);
    CHECK(w.document()->canvas().at(0, 0).ch != Glyph(U'H'));
    CHECK(menu->isEnabled());
    act(w, "reopenAuto")->trigger();
    checkMixed(w, path, bytes);
    CHECK(menu->isEnabled());

    // a new document isn't the .txt's: nothing to reopen
    act(w, "newFile")->trigger();
    CHECK_FALSE(menu->isEnabled());
}

TEST_CASE("an untitled IRC document is titled untitled.bwp, as Save writes a project", "[irc][read]") {
    MainWindow w;
    w.openInteractive(QString::fromStdString((bwtest::dataDir() / "irc-read" / "mixed.txt").string()));
    REQUIRE(w.document()->path().isEmpty());
    CHECK(w.windowTitle() == QStringLiteral("untitled.bwp[*] - Blockwright"));
}
