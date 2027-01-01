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
