// The drawing tools in the main window (PLAN §4, phase 2.1): the half-block,
// shade, glyph and colorize brushes, line, rectangle, ellipse, fill and the
// eyedropper, driven through the Tools menu and the mouse.

#include "canvas_view.h"
#include "document.h"
#include "draw_tools.h"
#include "main_window.h"
#include "tool.h"

#include "blockwright/glyph_sets.h"
#include "blockwright/halfblock.h"
#include "blockwright/ramp.h"
#include "blockwright/shapes.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QDockWidget>
#include <QToolButton>
#include <QRegion>
#include "undo_stack.h"

#include <algorithm>
#include <climits>
#include <functional>

// QtGui's shortcut dispatch, as QTest's key clicks use it: the focus
// widget sees ShortcutOverride, then the window's shortcuts get the key.
Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject* o, ulong timestamp, int k, Qt::KeyboardModifiers mods,
                                               const QString& text = QString(), bool autorep = false,
                                               ushort count = 1);

using namespace bw;

namespace {

QAction* act(MainWindow& w, const QString& name) {
    auto* a = w.findChild<QAction*>(name);
    REQUIRE(a);
    return a;
}

void press(QWidget* w, int k, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    QKeyEvent down(QEvent::KeyPress, k, mods);
    QApplication::sendEvent(w, &down);
    QKeyEvent up(QEvent::KeyRelease, k, mods);
    QApplication::sendEvent(w, &up);
}

// The view pixel in the middle of half-block pixel (x, py).
QPointF pixel(CanvasView* v, int x, int py) {
    const QRect r = v->cellRect(QPoint(x, py >> 1));
    return QPointF(r.center().x(), r.top() + r.height() * ((py & 1) ? 0.75 : 0.25));
}

void mouse(CanvasView* v, QEvent::Type type, int x, int py, Qt::MouseButton button = Qt::LeftButton) {
    const QPointF at = pixel(v, x, py);
    const Qt::MouseButtons held = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::MouseButtons(button);
    QMouseEvent e(type, at, v->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : button, held,
                  Qt::NoModifier);
    QApplication::sendEvent(v, &e);
}

// A drag through half-block pixels: press at the first, move through the
// rest, release at the last.
void drag(CanvasView* v, std::initializer_list<QPoint> points, Qt::MouseButton button = Qt::LeftButton) {
    const QPoint* p = points.begin();
    mouse(v, QEvent::MouseButtonPress, p->x(), p->y(), button);
    for (++p; p != points.end(); ++p)
        mouse(v, QEvent::MouseMove, p->x(), p->y(), button);
    const QPoint last = *(points.end() - 1);
    mouse(v, QEvent::MouseButtonRelease, last.x(), last.y(), button);
}

void use(MainWindow& w, const char* id) {
    act(w, QString::fromLatin1(id) + QStringLiteral("Tool"))->trigger();
    REQUIRE(w.tools()->active()->id() == QString::fromLatin1(id));
}

Cell cell(char32_t ch, std::uint8_t fg, std::uint8_t bg) {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    return c;
}

const Cell& at(MainWindow& w, int x, int y) { return w.document()->canvas().at(x, y); }

DragTool* dragTool(MainWindow& w) {
    auto* t = qobject_cast<DragTool*>(w.tools()->active());
    REQUIRE(t);
    return t;
}

// A key as the application delivers it: a shortcut takes it if one
// matches and the focus widget doesn't claim it, else the widget gets it.
void key(QWidget* w, int k, Qt::KeyboardModifiers mods) {
    if (!qt_sendShortcutOverrideEvent(w, 0, k, mods))
        press(w, k, mods);
}

} // namespace

TEST_CASE("half-block brush: a drag lands on release as one undo step") {
    MainWindow w;
    CanvasView* v = w.canvasView();
    UndoStack* undo = w.document()->undoStack();
    use(w, "halfBlock");
    v->setForeground(Red);
    v->setBackground(Blue);

    mouse(v, QEvent::MouseButtonPress, 2, 0);
    mouse(v, QEvent::MouseMove, 5, 0);
    // nothing written until release
    CHECK(undo->count() == 0);
    CHECK(at(w, 3, 0) == Cell{});
    mouse(v, QEvent::MouseButtonRelease, 5, 0);
    REQUIRE(undo->count() == 1);
    for (int x = 2; x <= 5; ++x)
        CHECK(at(w, x, 0) == cell(kUpperHalf, Red, Black));
    CHECK(at(w, 1, 0) == Cell{});
    CHECK(at(w, 6, 0) == Cell{});

    // the bottom halves: the cells fill up
    drag(v, {{2, 1}, {5, 1}});
    CHECK(undo->count() == 2);
    CHECK(at(w, 3, 0) == cell(U' ', Grey, Red));

    // the right button draws the background colour
    drag(v, {{0, 4}, {0, 5}}, Qt::RightButton);
    CHECK(at(w, 0, 2) == cell(U' ', Grey, Blue));

    // a diagonal is joined 4-connected
    drag(v, {{10, 10}, {13, 13}});
    for (const auto& [x, py] : line4(10, 10, 13, 13))
        CHECK(pickColour(w.document()->canvas(), x, py, false) == Color::indexed(Red));

    undo->undo();
    undo->undo();
    undo->undo();
    CHECK(at(w, 3, 0) == cell(kUpperHalf, Red, Black));
}

TEST_CASE("Esc, the undo key, undo and a tool switch end a drag") {
    MainWindow w;
    CanvasView* v = w.canvasView();
    UndoStack* undo = w.document()->undoStack();
    use(w, "halfBlock");
    v->setForeground(Red);

    // Esc drops the drag; the release then does nothing
    mouse(v, QEvent::MouseButtonPress, 0, 0);
    mouse(v, QEvent::MouseMove, 4, 0);
    press(v, Qt::Key_Escape);
    mouse(v, QEvent::MouseButtonRelease, 4, 0);
    CHECK(undo->count() == 0);
    CHECK(at(w, 2, 0) == Cell{});

    // switching tools lands it
    mouse(v, QEvent::MouseButtonPress, 0, 0);
    mouse(v, QEvent::MouseMove, 4, 0);
    use(w, "line");
    CHECK(undo->count() == 1);
    CHECK(at(w, 2, 0) == cell(kUpperHalf, Red, Black));
    mouse(v, QEvent::MouseButtonRelease, 4, 0);
    CHECK(undo->count() == 1);

    // the undo key drops the drag and undoes nothing (C4)
    mouse(v, QEvent::MouseButtonPress, 0, 4);
    mouse(v, QEvent::MouseMove, 4, 4);
    press(v, Qt::Key_Z, Qt::ControlModifier);
    CHECK_FALSE(dragTool(w)->dragging());
    mouse(v, QEvent::MouseButtonRelease, 4, 4);
    CHECK(undo->count() == 1);
    CHECK(undo->index() == 1);
    CHECK(at(w, 2, 0) == cell(kUpperHalf, Red, Black));
    CHECK(at(w, 2, 2) == Cell{});

    // Edit > Undo mid-drag undoes the step before, and drops the drag
    mouse(v, QEvent::MouseButtonPress, 0, 4);
    mouse(v, QEvent::MouseMove, 4, 4);
    act(w, QStringLiteral("undo"))->trigger();
    CHECK_FALSE(dragTool(w)->dragging());
    mouse(v, QEvent::MouseButtonRelease, 4, 4);
    CHECK(undo->index() == 0);
    CHECK(at(w, 2, 0) == Cell{});
    CHECK(at(w, 2, 2) == Cell{});
    // and so does redo
    mouse(v, QEvent::MouseButtonPress, 0, 4);
    mouse(v, QEvent::MouseMove, 4, 4);
    act(w, QStringLiteral("redo"))->trigger();
    CHECK_FALSE(dragTool(w)->dragging());
    mouse(v, QEvent::MouseButtonRelease, 4, 4);
    CHECK(undo->index() == 1);
    CHECK(at(w, 2, 2) == Cell{});
}
