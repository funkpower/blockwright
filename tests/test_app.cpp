// The GUI, headless (QT_QPA_PLATFORM=offscreen): the document, open/save
// round trips, zoom, the preview dock, undo/redo, F-key glyph sets, the
// palette, and an open-type-save smoke test.

#include "util.h"

#include "blockwright/cp437.h"
#include "blockwright/glyph.h"
#include "blockwright/glyph_sets.h"
#include "blockwright/xbin.h"

#include "canvas_view.h"
#include "document.h"
#include "main_window.h"
#include "message_box.h"
#include "palette_widget.h"
#include "scratch_settings.h"
#include "shown_palette.h"

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QGuiApplication>
#include <QFile>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include "undo_stack.h"
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStatusBar>
#include <QTemporaryDir>
#ifdef Q_OS_MACOS
#include <QFont>
#include <QWindow>
#include <qpa/qwindowsysteminterface_p.h>
#endif

#include <algorithm>
#include <map>
#include <optional>
#include <sstream>

using namespace bw;
namespace fs = std::filesystem;

namespace {

QString qpath(const fs::path& p) { return QString::fromStdString(p.string()); }

fs::path goldenDir() { return bwtest::dataDir() / "golden"; }

std::vector<fs::path> pieces() {
    std::vector<fs::path> out;
    for (const auto& e : fs::directory_iterator(goldenDir()))
        if (e.path().extension() == ".ans")
            out.push_back(e.path());
    std::sort(out.begin(), out.end());
    return out;
}

std::map<std::string, std::string> nonCanonical() {
    std::map<std::string, std::string> out;
    std::istringstream in(bwtest::readFile(goldenDir() / "NONCANONICAL"));
    std::string line;
    while (std::getline(in, line))
        if (!line.empty() && line[0] != '#')
            out[line.substr(0, line.find(' '))] = line;
    return out;
}

void key(QWidget* w, int k, const QString& text = {}) {
    QKeyEvent press(QEvent::KeyPress, k, Qt::NoModifier, text);
    QApplication::sendEvent(w, &press);
    QKeyEvent release(QEvent::KeyRelease, k, Qt::NoModifier, text);
    QApplication::sendEvent(w, &release);
}

void type(QWidget* w, const QString& text) {
    for (const QChar c : text)
        key(w, c.toUpper().unicode(), QString(c));
}

QAction* action(MainWindow& w, const char* name) {
    auto* a = w.findChild<QAction*>(QString::fromLatin1(name));
    REQUIRE(a);
    return a;
}

} // namespace

TEST_CASE("open then save of an unmodified golden piece") {
    const auto nc = nonCanonical();
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    for (const auto& path : pieces()) {
        const std::string name = path.filename().string();
        DYNAMIC_SECTION(name) {
            Document d;
            QString error;
            REQUIRE(d.load(qpath(path), &error));
            CHECK(d.path() == qpath(path));
            const QString out = tmp.filePath(QString::fromStdString(name));
            const AnsiOutput enc = d.encode();
            CHECK_FALSE(enc.lossy());
            REQUIRE(d.save(out, enc, &error));
            CHECK(d.path() == out);
            const std::string src = bwtest::readFile(path), saved = bwtest::readFile(out.toStdString());
            if (!nc.count(name)) {
                CHECK(saved == src);  // byte for byte, SAUCE included
            } else {
                // the writer's canonical form: a second open/save gives it back
                Document again;
                REQUIRE(again.load(out, &error));
                CHECK(again.canvas() == d.canvas());
                const QString out2 = out + QStringLiteral(".2");
                REQUIRE(again.save(out2, again.encode(), &error));
                CHECK(bwtest::readFile(out2.toStdString()) == saved);
            }
            // SAUCE survives either way
            const AnsiDocument reread = parseAnsi(saved);
            const AnsiDocument orig = parseAnsi(src);
            REQUIRE(reread.sauce.has_value() == orig.sauce.has_value());
            if (orig.sauce) {
                CHECK(reread.sauce->title == orig.sauce->title);
                CHECK(reread.sauce->author == orig.sauce->author);
                CHECK(reread.sauce->group == orig.sauce->group);
                CHECK(reread.sauce->date == orig.sauce->date);
                CHECK(reread.sauce->flags == orig.sauce->flags);
                CHECK(reread.sauce->comments == orig.sauce->comments);
            }
        }
    }
}

TEST_CASE("opening a bad file leaves the document alone") {
    QTemporaryDir tmp;
    Document d;
    QString error;
    CHECK_FALSE(d.load(tmp.filePath(QStringLiteral("missing.ans")), &error));
    CHECK_FALSE(error.isEmpty());
    CHECK_FALSE(d.load(tmp.path(), &error));
    QFile empty(tmp.filePath(QStringLiteral("empty.ans")));
    REQUIRE(empty.open(QIODevice::WriteOnly));
    empty.close();
    CHECK_FALSE(d.load(empty.fileName(), &error));
    CHECK(d.path().isEmpty());
    CHECK(d.canvas() == Canvas(80, 40));
}

TEST_CASE("smoke: open a golden piece, type AB, save and re-parse") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    MainWindow w;
    w.show();
    QString error;
    const fs::path src = goldenDir() / "tux.ans";
    REQUIRE(w.openFile(qpath(src), &error));
    CanvasView* v = w.canvasView();
    CHECK(v->cellCursor() == Cursor{0, 0});
    CHECK_FALSE(w.document()->isModified());

    key(v, Qt::Key_Down);
    key(v, Qt::Key_Right);
    key(v, Qt::Key_Right);
    CHECK(v->cellCursor() == Cursor{2, 1});
    type(v, QStringLiteral("AB"));
    CHECK(v->cellCursor() == Cursor{4, 1});
    CHECK(w.document()->isModified());
    CHECK(w.isWindowModified());

    // the preview's renderer (shared with the canvas view) is up to date
    QCoreApplication::processEvents();
    const_cast<CanvasRenderer&>(w.renderer()).flush();
    const auto& atlas = dynamic_cast<const AtlasRenderer&>(w.renderer());
    CHECK(atlas.cache() == renderCanvas(w.document()->canvas(), 8).convertToFormat(atlas.cache().format()));

    const QString out = tmp.filePath(QStringLiteral("typed.ans"));
    REQUIRE(w.saveFile(out, &error));
    CHECK_FALSE(w.document()->isModified());
    CHECK(w.document()->path() == out);

    const AnsiDocument orig = parseAnsi(bwtest::readFile(src));
    const AnsiDocument saved = parseAnsi(bwtest::readFile(out.toStdString()));
    const Cell a{U'A', Color::indexed(Grey), Color::indexed(Black), 0, false};
    const Cell b{U'B', Color::indexed(Grey), Color::indexed(Black), 0, false};
    CHECK(saved.canvas.at(2, 1) == a);
    CHECK(saved.canvas.at(3, 1) == b);
    // everything else is as it was, SAUCE included
    Canvas expect = orig.canvas;
    expect.at(2, 1) = a;
    expect.at(3, 1) = b;
    CHECK(saved.canvas == expect);
    REQUIRE(saved.sauce);
    CHECK(saved.sauce->title == orig.sauce->title);
    CHECK(saved.sauce->author == orig.sauce->author);
}

TEST_CASE("a lossy save is refused unless allowed") {
    QTemporaryDir tmp;
    MainWindow w;
    CellEdit e;
    e.changes.push_back({0, 0, Cell{}, Cell{U'★'}});
    REQUIRE(w.document()->edit(e));
    QString error;
    const QString out = tmp.filePath(QStringLiteral("lossy.ans"));
    CHECK_FALSE(w.saveFile(out, &error));
    CHECK(error.contains(QStringLiteral("'?'")));
    CHECK_FALSE(QFile::exists(out));
    CHECK(w.saveFile(out, &error, true));
    CHECK(QFile::exists(out));
}

TEST_CASE("XBIN and BIN open and save in the format their names give") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const fs::path xb = bwtest::dataDir() / "xbin";
    const std::string tux = bwtest::readFile(goldenDir() / "tux.ans");
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(qpath(xb / "tux.xb"), &error));
    CHECK(w.document()->canvas() == parseXbin(bwtest::readFile(xb / "tux.xb")).canvas);
    CHECK(w.document()->ansi().ice);
    const QString asXb = tmp.filePath(QStringLiteral("tux.xb")), asBin = tmp.filePath(QStringLiteral("tux.bin")),
                  asAns = tmp.filePath(QStringLiteral("tux.ans"));
    REQUIRE(w.saveFile(asXb, &error));
    CHECK(bwtest::readFile(asXb.toStdString()) == bwtest::readFile(xb / "tux.xb"));
    // XBIN's SAUCE names no font, so this BIN names none either
    REQUIRE(w.saveFile(asBin, &error));
    const std::string bin = bwtest::readFile(asBin.toStdString());
    CHECK(bin == writeBin(parseXbin(bwtest::readFile(xb / "tux.xb"))).bytes);
    CHECK(parseBin(bin).canvas == parseAnsi(tux).canvas);

    // a BIN made from the piece, read back and saved as .ans, is the piece
    REQUIRE(w.openFile(qpath(xb / "tux.bin"), &error));
    CHECK(w.document()->canvas() == parseAnsi(tux).canvas);
    REQUIRE(w.saveFile(asAns, &error));
    CHECK(bwtest::readFile(asAns.toStdString()) == tux);

    // an XBIN under another name is read by its header
    const QString disguised = tmp.filePath(QStringLiteral("xbin.ans"));
    REQUIRE(QFile::copy(qpath(xb / "tux.xb"), disguised));
    REQUIRE(w.openFile(disguised, &error));
    CHECK(w.document()->canvas() == parseAnsi(tux).canvas);

    // a bad XBIN is refused and the document stays
    const QString bad = tmp.filePath(QStringLiteral("bad.xb"));
    QFile f(bad);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("XBIN\x1a\x00\x00\x01\x00\x10\x00", 11);
    f.close();
    CHECK_FALSE(w.openFile(bad, &error));
    CHECK(error.contains(QStringLiteral("width 0")));
    CHECK(w.document()->path() == disguised);
}

TEST_CASE("an XBIN's palette and font are kept by an XBIN save and lost after a warning by any other") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const fs::path pf = bwtest::dataDir() / "xbin" / "tux-palette-font.xb";
    const std::string fixture = bwtest::readFile(pf);
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(qpath(pf), &error));
    REQUIRE(w.document()->ansi().palette);
    REQUIRE(w.document()->ansi().font);
    CHECK(w.document()->ansi().font->height == 8);

    // XBIN keeps both, and a save as XBIN is the file it was
    CHECK_FALSE(w.document()->encode(ArtFormat::Xbin).lossy());
    const QString again = tmp.filePath(QStringLiteral("again.xb"));
    REQUIRE(w.saveFile(again, &error));
    CHECK(bwtest::readFile(again.toStdString()) == fixture);

    // the others lose them: refused unless allowed, and the warning says so
    for (const ArtFormat f : {ArtFormat::Ansi, ArtFormat::Bin}) {
        const AnsiOutput out = w.document()->encode(f);
        CHECK(out.paletteDropped);
        CHECK(out.fontDropped);
    }
    const AnsiOutput lost = w.document()->encode(ArtFormat::Bin);
    CHECK(saveWarning(lost, false, ArtFormat::Bin).startsWith(QStringLiteral("Before saving as BIN:")));
    CHECK(saveWarning(lost, false, ArtFormat::Xbin).startsWith(QStringLiteral("Before saving as XBIN:")));
    CHECK(lossDescription(lost).contains(QStringLiteral("palette is left out")));
    CHECK(lossDescription(lost).contains(QStringLiteral("font is left out")));
    const QString ans = tmp.filePath(QStringLiteral("pf.ans")), bwp = tmp.filePath(QStringLiteral("pf.bwp"));
    CHECK_FALSE(w.saveFile(ans, &error));
    CHECK(error.contains(QStringLiteral("palette")));
    CHECK_FALSE(QFile::exists(ans));
    CHECK_FALSE(w.saveFile(bwp, &error));
    CHECK(error.contains(QStringLiteral("font")));
    CHECK_FALSE(QFile::exists(bwp));

    // saved as .ans anyway, the document is that file, which holds neither
    REQUIRE(w.saveFile(ans, &error, true));
    CHECK_FALSE(w.document()->ansi().palette);
    CHECK_FALSE(w.document()->ansi().font);
    CHECK_FALSE(w.document()->encode(ArtFormat::Bin).lossy());
    const QString plain = tmp.filePath(QStringLiteral("plain.xb"));
    REQUIRE(w.saveFile(plain, &error));
    CHECK(bwtest::readFile(plain.toStdString()) == bwtest::readFile(bwtest::dataDir() / "xbin" / "tux.xb"));

    // and a project save drops the font; it keeps the palette (#497)
    REQUIRE(w.openFile(qpath(pf), &error));
    REQUIRE(w.saveFile(bwp, &error, true));
    CHECK(w.document()->ansi().palette == parseXbin(bwtest::readFile(pf)).palette);
    CHECK_FALSE(w.document()->ansi().font);
}

// #319: the SAUCE fields an XBIN save drops are format state the undo
// stack holds, so the drop is a step of its own with the clean index after
// it. Undo brings them back as a change; redo drops them again, clean.
namespace {
int letterSpacing(MainWindow& w) {
    const auto& s = w.document()->ansi().sauce;
    return s ? s->letterSpacing() : 0;
}

// After a save that dropped the 9 px as one step: clean, 8 px; undo is 9 px
// and modified; redo is 8 px and clean again.
void checkDropStep(MainWindow& w, int stepsBefore) {
    UndoStack* undo = w.document()->undoStack();
    CHECK(undo->count() == stepsBefore + 1);
    CHECK(undo->index() == undo->count());
    CHECK(undo->undoText() == QStringLiteral("Save as XBIN"));
    CHECK(letterSpacing(w) == 0);
    CHECK_FALSE(w.document()->isModified());
    undo->undo();
    CHECK(letterSpacing(w) == 2);
    CHECK(w.document()->isModified());
    undo->redo();
    CHECK(letterSpacing(w) == 0);
    CHECK_FALSE(w.document()->isModified());
}
}  // namespace

TEST_CASE("an XBIN save that drops 9 px, aspect and font name drops them in one undo step") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    AnsiDocument d = parseAnsi(bwtest::readFile(bwtest::dataDir() / "golden" / "tux.ans"));
    REQUIRE(d.sauce);
    d.sauce->flags = 0x15;  // iCE, 9 px, square
    d.sauce->font = "Amiga Topaz 1";
    const QString in = tmp.filePath(QStringLiteral("flags.ans"));
    {
        const std::string bytes = writeAnsi(d).bytes;
        QFile f(in);
        REQUIRE(f.open(QIODevice::WriteOnly));
        REQUIRE(f.write(bytes.data(), qint64(bytes.size())) == qint64(bytes.size()));
    }
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(in, &error));
    REQUIRE(w.saveFile(tmp.filePath(QStringLiteral("flags.xb")), &error, true));
    // opened with them, so the drop is the only step
    checkDropStep(w, 0);
    w.document()->undoStack()->undo();
    const auto& s = w.document()->ansi().sauce;
    REQUIRE(s);
    CHECK(s->aspectRatio() != 0);
    CHECK(s->font == "Amiga Topaz 1");
    CHECK(w.document()->ansi().ice);
    w.document()->undoStack()->redo();
    CHECK(s->aspectRatio() == 0);
    CHECK(s->font.empty());
    CHECK(w.document()->ansi().ice);
}

TEST_CASE("Save As adds .ans and asks before replacing a file the dialog never saw") {
    QTemporaryDir tmp;
    const QString existing = tmp.filePath(QStringLiteral("piece.ans"));
    QFile f(existing);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("x");
    f.close();

    // "piece" passed the dialog's overwrite check, but "piece.ans" is what
    // gets written, and it exists
    SavePath p = resolveSavePath(tmp.filePath(QStringLiteral("piece")));
    CHECK(p.path == existing);
    CHECK(p.confirmOverwrite);
    // the dialog already asked about a name it returned whole
    p = resolveSavePath(existing);
    CHECK(p.path == existing);
    CHECK_FALSE(p.confirmOverwrite);
    // nothing there: nothing to ask
    p = resolveSavePath(tmp.filePath(QStringLiteral("fresh")));
    CHECK(p.path == tmp.filePath(QStringLiteral("fresh.ans")));
    CHECK_FALSE(p.confirmOverwrite);
    // another suffix is kept
    p = resolveSavePath(tmp.filePath(QStringLiteral("piece.txt")));
    CHECK(p.path == tmp.filePath(QStringLiteral("piece.txt")));
    CHECK_FALSE(p.confirmOverwrite);
}

namespace {

// The cells of the canvas that differ from `before`.
QRegion diff(const Canvas& a, const Canvas& b) {
    QRegion r;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x)
            if (a.at(x, y) != b.at(x, y))
                r |= QRect(x, y, 1, 1);
    return r;
}

} // namespace

TEST_CASE("undo and redo restore the cells, the cursor and the modified flag") {
    MainWindow w;
    Document* d = w.document();
    CanvasView* v = w.canvasView();
    QAction* undo = action(w, "undo");
    QAction* redo = action(w, "redo");
    CHECK(undo->shortcut() == QKeySequence(QKeySequence::Undo));
    CHECK(redo->shortcut() == QKeySequence(QKeySequence::Redo));
    CHECK_FALSE(undo->isEnabled());

    std::vector<QRegion> repainted;
    QObject::connect(d, &Document::cellsChanged, [&](const QRegion& r) { repainted.push_back(r); });

    key(v, Qt::Key_Down);
    type(v, QStringLiteral("ab"));
    key(v, Qt::Key_Backspace);
    const Canvas typed = d->canvas();
    CHECK(typed.at(0, 1).ch == U'a');
    CHECK(typed.at(1, 1) == Cell{});
    CHECK(d->undoStack()->count() == 3);  // one command per key
    CHECK(undo->isEnabled());

    undo->trigger();  // the Backspace
    CHECK(d->canvas().at(1, 1).ch == U'b');
    CHECK(v->cellCursor() == Cursor{2, 1});
    CHECK(d->isModified());
    undo->trigger();  // b
    CHECK(d->canvas().at(1, 1) == Cell{});
    CHECK(v->cellCursor() == Cursor{1, 1});
    undo->trigger();  // a
    CHECK(d->canvas() == Canvas(80, 40));
    CHECK(v->cellCursor() == Cursor{0, 1});
    CHECK_FALSE(d->isModified());
    CHECK_FALSE(w.isWindowModified());
    CHECK_FALSE(undo->isEnabled());

    redo->trigger();
    redo->trigger();
    redo->trigger();
    CHECK(d->canvas() == typed);
    CHECK(v->cellCursor() == Cursor{1, 1});
    CHECK(d->isModified());
    CHECK(w.isWindowModified());

    // every change, undo and redo repainted just the one cell it touched
    REQUIRE(repainted.size() == 9);
    for (const QRegion& r : repainted)
        CHECK(r.rectCount() == 1);
    CHECK(repainted[3] == QRegion(1, 1, 1, 1));
    CHECK(repainted[5] == QRegion(0, 1, 1, 1));

    // the renderer's cache followed
    QCoreApplication::processEvents();
    const_cast<CanvasRenderer&>(w.renderer()).flush();
    const auto& atlas = dynamic_cast<const AtlasRenderer&>(w.renderer());
    CHECK(atlas.cache() == renderCanvas(d->canvas(), 8).convertToFormat(atlas.cache().format()));

    // a new edit after an undo drops the redo
    undo->trigger();  // the Backspace again: b is back, the cursor after it
    type(v, QStringLiteral("z"));
    CHECK_FALSE(redo->isEnabled());
    CHECK(d->canvas().at(1, 1).ch == U'b');
    CHECK(d->canvas().at(2, 1).ch == U'z');
}

TEST_CASE("undoing back to the saved state clears the modified flag") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    MainWindow w;
    Document* d = w.document();
    CanvasView* v = w.canvasView();
    QAction* undo = action(w, "undo");
    QAction* redo = action(w, "redo");
    QString error;
    const fs::path src = goldenDir() / "tux.ans";
    REQUIRE(w.openFile(qpath(src), &error));
    const Canvas orig = d->canvas();

    type(v, QStringLiteral("A"));
    const QString out = tmp.filePath(QStringLiteral("saved.ans"));
    REQUIRE(w.saveFile(out, &error));
    CHECK_FALSE(d->isModified());
    const Canvas saved = d->canvas();

    // edit after the save, then undo back to it
    type(v, QStringLiteral("B"));
    CHECK(d->isModified());
    undo->trigger();
    CHECK_FALSE(d->isModified());
    CHECK_FALSE(w.isWindowModified());
    CHECK(d->canvas() == saved);
    CHECK(diff(d->canvas(), orig) == QRegion(0, 0, 1, 1));

    // past the save is modified again, and redo comes back to it
    undo->trigger();
    CHECK(d->isModified());
    CHECK(d->canvas() == orig);
    redo->trigger();
    CHECK_FALSE(d->isModified());
    CHECK(d->canvas() == saved);

    // undo past the save and edit: the saved state can't come back
    undo->trigger();
    type(v, QStringLiteral("C"));
    CHECK(d->isModified());
    undo->trigger();
    CHECK(d->isModified());  // the canvas is the original, not the saved one
    CHECK(d->canvas() == orig);

    // opening a file starts a fresh stack, clean
    REQUIRE(w.openFile(out, &error));
    CHECK_FALSE(d->isModified());
    CHECK_FALSE(undo->isEnabled());
    CHECK_FALSE(redo->isEnabled());
    CHECK(d->undoStack()->isClean());
    // and New does too
    type(v, QStringLiteral("x"));
    CHECK(undo->isEnabled());
    d->clear();
    CHECK_FALSE(undo->isEnabled());
    CHECK_FALSE(d->isModified());
}

#ifdef Q_OS_MACOS
// Cocoa never makes a popup the key window: a menu or a combo box's list opens
// over the window that stays active. The offscreen platform activates every
// window it shows, popups too, and Qt on macOS acts on an activation even
// while a popup is open, so closing the popup would deactivate the main
// window and end a stroke a real Mac keeps. These tests see the Mac's order:
// a popup never takes the focus window.
namespace {
struct PopupsStayInactive : QWindowSystemEventHandler {
    bool sendEvent(QWindowSystemInterfacePrivate::WindowSystemEvent* e) override {
        if (e->type == QWindowSystemInterfacePrivate::FocusWindow) {
            const auto* focus = static_cast<QWindowSystemInterfacePrivate::FocusWindowEvent*>(e);
            if (focus->focused && focus->focused->type() == Qt::Popup)
                return true;
        }
        return QWindowSystemEventHandler::sendEvent(e);
    }
};
}
#endif

// Each test case starts from the settings a fresh run has, as it does when
// ctest runs it in a process of its own, so a window an earlier case closed
// (saving its layout) or a setting it changed can't reach the next one (#249).
// The same goes for the shown palette, a process-wide singleton: a case that
// ends on another palette would otherwise change what the next window's
// colour lists draw in, by test order (#580).
class FreshSettings : public Catch::EventListenerBase {
public:
    using Catch::EventListenerBase::EventListenerBase;
    void testCaseStarting(const Catch::TestCaseInfo&) override {
        if (!bwtest::resetScratchSettings()) {
            std::fprintf(stderr, "the app's settings are not in the scratch directory; not clearing them\n");
            std::exit(1);
        }
        bw::ShownPalette::instance().set(bw::kPalette);
        // the system clipboard is shared by every case: a Copy must not leave
        // Paste enabled for the next one
        if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance()))
            app->clipboard()->clear();
    }
};
CATCH_REGISTER_LISTENER(FreshSettings)

int main(int argc, char** argv) {
    // Every window here reads its Library from empty scratch directories,
    // never the user's real one, and keeps its settings, and Qt's own, in
    // the same scratch directory.
    QTemporaryDir libraries;
    qputenv("BLOCKWRIGHT_BUNDLED_LIBRARY", QFile::encodeName(libraries.filePath(QStringLiteral("bundled"))));
    qputenv("BLOCKWRIGHT_USER_LIBRARY", QFile::encodeName(libraries.filePath(QStringLiteral("user"))));
    bwtest::useScratchSettings(libraries);
    // and writes its recovery copies there too
    bw::recovery::setDirectory(libraries.filePath(QStringLiteral("recovery")));
#ifdef Q_OS_MACOS
    // A Mac's screens are 72 dpi to Qt, and its styles scale their metrics
    // from that base, but the offscreen platform's screen says 96, which
    // makes every scroll bar, frame and margin a third larger than a Mac
    // draws them. So the screen here is a Mac's, and the font Cocoa gives
    // an application, the 13 pt system font, is set below in place of the
    // offscreen platform's.
    if (qgetenv("QT_QPA_PLATFORM") == "offscreen") {
        QFile config(libraries.filePath(QStringLiteral("offscreen.json")));
        if (!config.open(QIODevice::WriteOnly) ||
            config.write(R"({"screens": [{"name": "Mac", "x": 0, "y": 0, "width": 800, "height": 800,)"
                         R"( "logicalDpi": 72, "logicalBaseDpi": 72, "dpr": 1}]})") < 0)
            return 1;
        config.close();
        qputenv("QT_QPA_PLATFORM", "offscreen:configfile=" + QFile::encodeName(config.fileName()));
    }
#endif
    QApplication app(argc, argv);
    // BW_TEST_HEADING_BOXES=1 makes every box a macOS one, its title the
    // heading and its message the informative text, so a run on any platform
    // catches a test that reads a box's text() for its message.
    if (qEnvironmentVariableIntValue("BW_TEST_HEADING_BOXES"))
        bw::useHeadingBoxes(true);
#ifdef Q_OS_MACOS
    if (QGuiApplication::platformName() == QStringLiteral("offscreen"))
        QApplication::setFont(QFont(QStringLiteral(".AppleSystemUIFont"), 13));
    PopupsStayInactive popupsStayInactive;
    QWindowSystemInterfacePrivate::installWindowSystemEventHandler(&popupsStayInactive);
    const int failed = Catch::Session().run(argc, argv);
    QWindowSystemInterfacePrivate::removeWindowSystemEventhandler(&popupsStayInactive);
    return failed;
#else
    return Catch::Session().run(argc, argv);
#endif
}
