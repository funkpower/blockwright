// Cut, Copy and Paste through the system clipboard (PLAN §4, System
// clipboard): QGuiApplication::clipboard(), which the offscreen platform
// keeps in the process.

#include "canvas_view.h"
#include "document.h"
#include "main_window.h"
#include "select_tool.h"
#include "tool.h"

#include "util.h"

#include "blockwright/clip_text.h"
#include "blockwright/irc.h"
#include "blockwright/palette.h"
#include "blockwright/sauce.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QMimeData>
#include <QStatusBar>
#include "undo_stack.h"

using namespace bw;

namespace {

void press(QWidget* w, int k, const QString& text = {}) {
    QKeyEvent down(QEvent::KeyPress, k, Qt::NoModifier, text);
    QApplication::sendEvent(w, &down);
    QKeyEvent up(QEvent::KeyRelease, k, Qt::NoModifier, text);
    QApplication::sendEvent(w, &up);
}

QAction* act(MainWindow& w, const char* name) {
    auto* a = w.findChild<QAction*>(QString::fromLatin1(name));
    REQUIRE(a);
    return a;
}

QString row(MainWindow& w, int x, int y, int n) {
    QString s;
    for (int i = 0; i < n; ++i) {
        const char32_t ch = w.document()->canvas().at(x + i, y).ch.codePoint().value();
        s += QString::fromUcs4(&ch, 1);
    }
    return s;
}

// Types `text` from (x, y) in keyboard mode, in the pen's colours.
void write(MainWindow& w, int x, int y, const QString& text) {
    w.tools()->setActive(QStringLiteral("keyboard"));
    w.canvasView()->setCellCursor({x, y});
    for (const QChar c : text)
        press(w.canvasView(), c.toUpper().unicode(), QString(c));
}

QClipboard* clipboard() {
    QClipboard* c = QGuiApplication::clipboard();
    REQUIRE(c);
    return c;
}

// Pastes at `cell` and lands it with Enter.
void pasteAt(MainWindow& w, QPoint cell) {
    w.canvasView()->setCellCursor({cell.x(), cell.y()});
    act(w, "paste")->trigger();
    REQUIRE(w.selectTool()->floating());
    press(w.canvasView(), Qt::Key_Return);
}

} // namespace

TEST_CASE("Copy puts the selection on the system clipboard as text, IRC and ANSI", "[clipboard]") {
    MainWindow w;
    write(w, 0, 0, QStringLiteral("ab"));
    write(w, 0, 1, QStringLiteral("c"));
    act(w, "selectTool")->trigger();
    w.selectTool()->select({0, 0, 3, 2});
    act(w, "copy")->trigger();

    const QMimeData* mime = clipboard()->mimeData();
    REQUIRE(mime);
    CHECK(mime->text() == QStringLiteral("ab\nc"));
    const Document* doc = w.document();
    const CellBlock& cells = w.selectTool()->clipboard();
    REQUIRE(cells.width == 3);
    CHECK(mime->data(QLatin1String(clip::kIrcMime)).toStdString() ==
          clip::ircText(cells, doc->ansi().ice, doc->target(), doc->sentIrcColours()));
    CHECK(mime->data(QLatin1String(clip::kAnsiMime)).toStdString() == clip::ansiText(cells, doc->ansi().ice));
    CHECK_FALSE(mime->data(QLatin1String(clip::kCopyMime)).isEmpty());
}

TEST_CASE("Cut puts the cells on the system clipboard too", "[clipboard]") {
    MainWindow w;
    write(w, 0, 0, QStringLiteral("cut"));
    act(w, "selectTool")->trigger();
    w.selectTool()->select({0, 0, 3, 1});
    act(w, "cut")->trigger();
    CHECK(row(w, 0, 0, 3) == QStringLiteral("   "));
    CHECK(clipboard()->text() == QStringLiteral("cut"));
}

TEST_CASE("Paste of our own copy, unchanged, floats the cells as they were", "[clipboard]") {
    MainWindow w;
    CanvasView* v = w.canvasView();
    // an RGB colour no mIRC colour is: IRC text would bring back another
    Pen pen;
    pen.fg = Color::fromRgb({0x12, 0x34, 0x56});
    v->setPen(pen);
    write(w, 0, 0, QStringLiteral("rgb"));
    act(w, "selectTool")->trigger();
    w.selectTool()->select({0, 0, 3, 1});
    act(w, "copy")->trigger();
    const CellBlock viaIrc = clip::readText(
        clipboard()->mimeData()->data(QLatin1String(clip::kIrcMime)).toStdString(), Pen{}, clip::TextKind::Irc);
    REQUIRE_FALSE(viaIrc.empty());
    REQUIRE_FALSE(viaIrc.at(0, 0).fg == pen.fg);

    pasteAt(w, {5, 2});
    CHECK(row(w, 5, 2, 3) == QStringLiteral("rgb"));
    CHECK(w.document()->canvas().at(5, 2).fg == pen.fg);
}

TEST_CASE("Paste of another program's text floats it in the pen's colours", "[clipboard]") {
    MainWindow w;
    Pen pen;
    pen.fg = Color::indexed(Yellow);
    pen.bg = Color::indexed(Blue);
    w.canvasView()->setPen(pen);
    CHECK_FALSE(act(w, "paste")->isEnabled());
    clipboard()->setText(QStringLiteral("hi\nyo"));
    // nothing copied in the app: the system clipboard's text enables Paste
    REQUIRE(act(w, "paste")->isEnabled());

    bw::UndoStack* undo = w.document()->undoStack();
    const int before = undo->count();
    pasteAt(w, {3, 1});
    CHECK(row(w, 3, 1, 2) == QStringLiteral("hi"));
    CHECK(row(w, 3, 2, 2) == QStringLiteral("yo"));
    const Cell& h = w.document()->canvas().at(3, 1);
    CHECK(h.fg == pen.fg);
    CHECK(h.bg == pen.bg);
    CHECK(undo->count() == before + 1);
}

TEST_CASE("Paste reads mIRC codes and ANSI escapes in the clipboard's text", "[clipboard]") {
    MainWindow w;
    clipboard()->setText(QStringLiteral("\x03" "04,02ab"));
    pasteAt(w, {0, 0});
    CHECK(row(w, 0, 0, 2) == QStringLiteral("ab"));
    CHECK(w.document()->canvas().at(0, 0).fg == Color::indexed(irc::paletteOfMirc(4)));
    CHECK(w.document()->canvas().at(0, 0).bg == Color::indexed(irc::paletteOfMirc(2)));

    clipboard()->setText(QStringLiteral("\x1b[0;31;44mcd\x1b[0m"));
    pasteAt(w, {0, 1});
    CHECK(row(w, 0, 1, 2) == QStringLiteral("cd"));
    CHECK(w.document()->canvas().at(1, 1).fg == Color::indexed(Red));
    CHECK(w.document()->canvas().at(1, 1).bg == Color::indexed(Blue));
}

TEST_CASE("Another Blockwright's copy pastes from its IRC text", "[clipboard]") {
    MainWindow w;
    auto* mime = new QMimeData;
    mime->setText(QStringLiteral("ab"));
    mime->setData(QLatin1String(clip::kIrcMime), QByteArray("\x03" "04,02ab\n"));
    mime->setData(QLatin1String(clip::kCopyMime), QByteArray("not-this-window"));
    clipboard()->setMimeData(mime);
    pasteAt(w, {0, 0});
    CHECK(row(w, 0, 0, 2) == QStringLiteral("ab"));
    CHECK(w.document()->canvas().at(1, 0).bg == Color::indexed(irc::paletteOfMirc(2)));
}

TEST_CASE("Text copied elsewhere after our copy is what pastes", "[clipboard]") {
    MainWindow w;
    write(w, 0, 0, QStringLiteral("ab"));
    act(w, "selectTool")->trigger();
    w.selectTool()->select({0, 0, 2, 1});
    act(w, "copy")->trigger();
    clipboard()->setText(QStringLiteral("zz"));
    pasteAt(w, {0, 3});
    CHECK(row(w, 0, 3, 2) == QStringLiteral("zz"));

    // with no text on the system clipboard the app's own cells paste
    clipboard()->clear();
    pasteAt(w, {0, 4});
    CHECK(row(w, 0, 4, 2) == QStringLiteral("ab"));
}

TEST_CASE("A text paste lands under the paste rules: a locked layer refuses it", "[clipboard]") {
    MainWindow w;
    Document* doc = w.document();
    REQUIRE(doc->setLayerLocked(doc->activeLayer(), true));
    clipboard()->setText(QStringLiteral("hi"));
    const Canvas before = doc->canvas();
    const int steps = doc->undoStack()->count();
    w.canvasView()->setCellCursor({0, 0});
    act(w, "paste")->trigger();
    press(w.canvasView(), Qt::Key_Return);
    CHECK(doc->canvas() == before);
    CHECK(doc->undoStack()->count() == steps);
    CHECK(w.statusBar()->currentMessage().contains(QStringLiteral("locked")));
}

TEST_CASE("Blank clipboard text pastes nothing and says so", "[clipboard]") {
    MainWindow w;
    clipboard()->setText(QStringLiteral("   \n"));
    act(w, "paste")->trigger();
    CHECK_FALSE(w.selectTool()->floating());
    CHECK(w.statusBar()->currentMessage() == QStringLiteral("Nothing to paste: the clipboard's text is blank"));
}

TEST_CASE("SGR-only clipboard text says it is blank", "[clipboard]") {
    MainWindow w;
    clipboard()->setText(QStringLiteral("\x1b[0m\n"));
    act(w, "paste")->trigger();
    CHECK_FALSE(w.selectTool()->floating());
    CHECK(w.statusBar()->currentMessage() == QStringLiteral("Nothing to paste: the clipboard's text is blank"));
}

TEST_CASE("A refused Cut leaves the system clipboard as it was", "[clipboard]") {
    MainWindow w;
    write(w, 0, 0, QStringLiteral("cut"));
    act(w, "selectTool")->trigger();
    w.selectTool()->select({0, 0, 3, 1});
    Document* doc = w.document();
    REQUIRE(doc->setLayerLocked(doc->activeLayer(), true));
    clipboard()->setText(QStringLiteral("other"));
    const Canvas before = doc->canvas();
    act(w, "cut")->trigger();
    CHECK(doc->canvas() == before);
    CHECK(clipboard()->text() == QStringLiteral("other"));
    CHECK_FALSE(clipboard()->mimeData()->hasFormat(QLatin1String(clip::kCopyMime)));
    CHECK(w.selectTool()->clipboard().empty());
}

TEST_CASE("A paste cut down by the caps says so", "[clipboard]") {
    MainWindow w;
    clipboard()->setText(QString(500, QLatin1Char('a')) + QStringLiteral("\nb"));
    w.canvasView()->setCellCursor({0, 0});
    act(w, "paste")->trigger();
    REQUIRE(w.selectTool()->floating());
    CHECK(w.statusBar()->currentMessage().contains(QStringLiteral("cut at 400 columns")));

    MainWindow other;
    clipboard()->setText(QStringLiteral("a\nb"));
    act(other, "paste")->trigger();
    REQUIRE(other.selectTool()->floating());
    CHECK_FALSE(other.statusBar()->currentMessage().contains(QStringLiteral("cut at")));
}

TEST_CASE("A pasted piece with a SAUCE record isn't reported as cut", "[clipboard]") {
    MainWindow w;
    const std::string art = "\x1b[31m" + std::string(320, 'a');
    clipboard()->setText(QString::fromStdString(art + bw::encodeSauce(bw::Sauce::fresh(320, 1), std::uint32_t(art.size()))));
    act(w, "paste")->trigger();
    CHECK(w.selectTool()->floating());
    CHECK(w.statusBar()->currentMessage() == QString());
}
