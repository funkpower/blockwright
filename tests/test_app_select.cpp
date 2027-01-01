// The selection tool, mirror mode, guides and reference layers in the
// main window (PLAN §4), driven through the menus, keys and mouse.

#include "canvas_view.h"
#include "document.h"
#include "main_window.h"
#include "message_box.h"
#include "reference_scale.h"
#include "select_tool.h"
#include "tool.h"

#include "system_input.h"
#include "util.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QFile>
#include <QImage>
#include <QKeyEvent>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QMouseEvent>
#include <QPainter>
#include <QPointingDevice>
#include <QSet>
#include <QStatusBar>
#include <QTabletEvent>
#include <QTemporaryDir>
#include <string_view>
#include <QTimer>
#include "undo_stack.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <vector>

using namespace bw;

namespace {

void press(QWidget* w, int k, const QString& text = {}) {
    QKeyEvent down(QEvent::KeyPress, k, Qt::NoModifier, text);
    QApplication::sendEvent(w, &down);
    QKeyEvent up(QEvent::KeyRelease, k, Qt::NoModifier, text);
    QApplication::sendEvent(w, &up);
}

void typeText(QWidget* w, const QString& text) {
    for (const QChar c : text)
        press(w, c.toUpper().unicode(), QString(c));
}

void mouse(CanvasView* v, QEvent::Type type, QPoint cell) {
    const QPointF at = v->cellRect(cell).center();
    const Qt::MouseButton button = Qt::LeftButton;
    const Qt::MouseButtons held = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent e(type, at, v->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : button, held,
                  Qt::NoModifier);
    QApplication::sendEvent(v, &e);
}

void click(CanvasView* v, QPoint cell) {
    mouse(v, QEvent::MouseButtonPress, cell);
    mouse(v, QEvent::MouseButtonRelease, cell);
}

QAction* act(MainWindow& w, const char* name) {
    auto* a = w.findChild<QAction*>(QString::fromLatin1(name));
    REQUIRE(a);
    return a;
}

// The glyphs of row `y` from column `x`, `n` cells.
QString row(MainWindow& w, int x, int y, int n) {
    QString s;
    for (int i = 0; i < n; ++i) {
        const char32_t ch = w.document()->canvas().at(x + i, y).ch.codePoint().value();
        s += QString::fromUcs4(&ch, 1);
    }
    return s;
}

// Types `text` from (x, y) in keyboard mode.
void write(MainWindow& w, int x, int y, const QString& text) {
    w.tools()->setActive(QStringLiteral("keyboard"));
    w.canvasView()->setCellCursor({x, y});
    typeText(w.canvasView(), text);
}

} // namespace

TEST_CASE("copy and paste float the cells; Enter stamps them as one undo step") {
    MainWindow w;
    CanvasView* v = w.canvasView();
    UndoStack* undo = w.document()->undoStack();
    write(w, 0, 0, QStringLiteral("ab"));
    const int typed = undo->count();
    CHECK_FALSE(act(w, "paste")->isEnabled());

    act(w, "selectTool")->trigger();
    w.selectTool()->select({0, 0, 2, 1});
    CHECK(act(w, "copy")->isEnabled());
    act(w, "copy")->trigger();
    REQUIRE(act(w, "paste")->isEnabled());

    v->setCellCursor({5, 2});
    act(w, "paste")->trigger();
    REQUIRE(w.selectTool()->floating());
    CHECK(w.selectTool()->floatingPos() == QPoint(5, 2));
    // Floating cells are only drawn until stamped.
    CHECK(row(w, 5, 2, 2) == QStringLiteral("  "));
    CHECK(undo->count() == typed);

    press(v, Qt::Key_Return);
    CHECK_FALSE(w.selectTool()->floating());
    CHECK(row(w, 5, 2, 2) == QStringLiteral("ab"));
    CHECK(w.selectTool()->selection().bounds() == CellRect{5, 2, 2, 1});
    CHECK(undo->count() == typed + 1);

    undo->undo();
    CHECK(row(w, 5, 2, 2) == QStringLiteral("  "));
    CHECK(row(w, 0, 0, 2) == QStringLiteral("ab"));
}

TEST_CASE("cut clears the selection as one undo step") {
    MainWindow w;
    UndoStack* undo = w.document()->undoStack();
    write(w, 0, 0, QStringLiteral("cut"));
    const int typed = undo->count();
    act(w, "selectTool")->trigger();
    w.selectTool()->select({0, 0, 3, 1});
    act(w, "cut")->trigger();
    CHECK(row(w, 0, 0, 3) == QStringLiteral("   "));
    CHECK(undo->count() == typed + 1);
    CHECK(w.selectTool()->clipboard().width == 3);

    w.canvasView()->setCellCursor({0, 1});
    act(w, "paste")->trigger();
    press(w.canvasView(), Qt::Key_Enter);
    CHECK(row(w, 0, 1, 3) == QStringLiteral("cut"));

    undo->undo();
    undo->undo();
    CHECK(row(w, 0, 0, 3) == QStringLiteral("cut"));
    CHECK(row(w, 0, 1, 3) == QStringLiteral("   "));
}

TEST_CASE("the floating selection moves with arrows and Esc puts it back") {
    MainWindow w;
    CanvasView* v = w.canvasView();
    UndoStack* undo = w.document()->undoStack();
    write(w, 0, 0, QStringLiteral("ab"));
    const int typed = undo->count();
    act(w, "selectTool")->trigger();
    w.selectTool()->select({0, 0, 2, 1});

    press(v, Qt::Key_Right);
    REQUIRE(w.selectTool()->floating());
    CHECK(w.selectTool()->floatingPos() == QPoint(1, 0));
    CHECK(row(w, 0, 0, 3) == QStringLiteral("ab "));

    press(v, Qt::Key_Escape);
    CHECK_FALSE(w.selectTool()->floating());
    CHECK(w.selectTool()->selection().bounds() == CellRect{0, 0, 2, 1});
    CHECK(row(w, 0, 0, 3) == QStringLiteral("ab "));
    CHECK(undo->count() == typed);

    press(v, Qt::Key_Down);
    press(v, Qt::Key_Right);
    press(v, Qt::Key_Right);
    press(v, Qt::Key_Return);
    CHECK(row(w, 0, 0, 2) == QStringLiteral("  "));
    CHECK(row(w, 2, 1, 2) == QStringLiteral("ab"));
    CHECK(undo->count() == typed + 1);
    undo->undo();
    CHECK(row(w, 0, 0, 2) == QStringLiteral("ab"));
    CHECK(row(w, 2, 1, 2) == QStringLiteral("  "));

    // Enter with nothing floating is keyboard mode's: the next line.
    w.canvasView()->setCellCursor({4, 5});
    press(v, Qt::Key_Return);
    CHECK(v->cellCursor() == Cursor{0, 6});

    // Esc with nothing floating deselects.
    w.selectTool()->select({0, 0, 1, 1});
    press(v, Qt::Key_Escape);
    CHECK(w.selectTool()->selection().empty());
}

TEST_CASE("undo under a floating selection drops it and leaves the undone cells") {
    // #35: the float kept the cells it was lifted with, and Enter wrote them
    // over what the undo put back
    MainWindow w;
    CanvasView* v = w.canvasView();
    UndoStack* undo = w.document()->undoStack();
    write(w, 0, 0, QStringLiteral("A"));
    write(w, 0, 0, QStringLiteral("B"));
    act(w, "selectTool")->trigger();
    w.selectTool()->select({0, 0, 1, 1});
    press(v, Qt::Key_Right);
    REQUIRE(w.selectTool()->floating());

    undo->undo();
    CHECK_FALSE(w.selectTool()->floating());
    CHECK(row(w, 0, 0, 2) == QStringLiteral("A "));
    CHECK(w.selectTool()->selection().bounds() == CellRect{0, 0, 1, 1});
    press(v, Qt::Key_Return);
    CHECK(row(w, 0, 0, 2) == QStringLiteral("A "));

    // redo does the same
    press(v, Qt::Key_Right);
    REQUIRE(w.selectTool()->floating());
    undo->redo();
    CHECK_FALSE(w.selectTool()->floating());
    CHECK(row(w, 0, 0, 2) == QStringLiteral("B "));
}

TEST_CASE("losing focus while dragging a paste keeps the paste") {
    // #35: focus loss cancelled the tool, which threw the paste away
    MainWindow w;
    CanvasView* v = w.canvasView();
    write(w, 0, 0, QStringLiteral("A"));
    act(w, "selectTool")->trigger();
    w.selectTool()->select({0, 0, 1, 1});
    act(w, "copy")->trigger();
    v->setCellCursor({5, 0});
    act(w, "paste")->trigger();
    REQUIRE(w.selectTool()->floating());
    mouse(v, QEvent::MouseButtonPress, {5, 0});
    mouse(v, QEvent::MouseMove, {7, 0});
    REQUIRE(w.selectTool()->floatingPos() == QPoint(7, 0));
    QFocusEvent out(QEvent::FocusOut, Qt::ActiveWindowFocusReason);
    QApplication::sendEvent(v, &out);
    CHECK(w.selectTool()->floating());
    CHECK(w.selectTool()->floatingPos() == QPoint(5, 0));
    press(v, Qt::Key_Return);
    CHECK(row(w, 0, 0, 8) == QStringLiteral("A    A  "));
}

TEST_CASE("saving writes a floating selection where it floats") {
    // #35: Save wrote the canvas without the floating cells
    MainWindow w;
    CanvasView* v = w.canvasView();
    write(w, 0, 0, QStringLiteral("AB"));
    act(w, "selectTool")->trigger();
    w.selectTool()->select({0, 0, 2, 1});
    act(w, "copy")->trigger();
    v->setCellCursor({5, 1});
    act(w, "paste")->trigger();
    REQUIRE(w.selectTool()->floating());
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pasted.ans"));
    QString error;
    REQUIRE(w.saveFile(path, &error));
    CHECK_FALSE(w.selectTool()->floating());
    CHECK_FALSE(w.document()->isModified());

    MainWindow reopened;
    REQUIRE(reopened.openFile(path, &error));
    CHECK(row(reopened, 5, 1, 2) == QStringLiteral("AB"));

    // A moved selection is saved moved.
    w.selectTool()->select({0, 0, 2, 1});
    press(v, Qt::Key_Down);
    press(v, Qt::Key_Down);
    REQUIRE(w.selectTool()->floating());
    REQUIRE(w.saveFile(path, &error));
    MainWindow moved;
    REQUIRE(moved.openFile(path, &error));
    CHECK(row(moved, 0, 0, 2) == QStringLiteral("  "));
    CHECK(row(moved, 0, 2, 2) == QStringLiteral("AB"));
}

TEST_CASE("a paste on a clean canvas is an unsaved change") {
    // #35: New dropped the paste without asking
    MainWindow w;
    CanvasView* v = w.canvasView();
    write(w, 0, 0, QStringLiteral("A"));
    act(w, "selectTool")->trigger();
    w.selectTool()->select({0, 0, 1, 1});
    act(w, "copy")->trigger();
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    QString error;
    REQUIRE(w.saveFile(dir.filePath(QStringLiteral("clean.ans")), &error));
    v->setCellCursor({5, 0});
    act(w, "paste")->trigger();
    REQUIRE(w.selectTool()->floating());
    REQUIRE_FALSE(w.document()->isModified());

    // New asks first; Cancel keeps the canvas, with the paste stamped.
    QString asked;
    QTimer answer;
    answer.setInterval(10);
    QObject::connect(&answer, &QTimer::timeout, [&] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            answer.stop();
            asked = boxText(box);
            box->button(QMessageBox::Cancel)->click();
        }
    });
    answer.start();
    w.newFile();
    answer.stop();
    CHECK(asked == QStringLiteral("The canvas has unsaved changes."));
    CHECK(w.document()->isModified());
    CHECK_FALSE(w.selectTool()->floating());
    CHECK(row(w, 0, 0, 6) == QStringLiteral("A    A"));
}

namespace {

const QString kNoFit = QStringLiteral("Nothing turned: the turned selection wouldn't fit on the canvas");

// Two rows of letters at (x, y), then the Select tool with them selected.
void selectStrip(MainWindow& w, int x, int y) {
    write(w, x, y, QStringLiteral("abcdef"));
    write(w, x, y + 1, QStringLiteral("ghijkl"));
    act(w, "selectTool")->trigger();
    w.selectTool()->select({x, y, 6, 2});
}

void checkStrip(MainWindow& w, int x, int y) {
    CHECK(row(w, x, y, 6) == QStringLiteral("abcdef"));
    CHECK(row(w, x, y + 1, 6) == QStringLiteral("ghijkl"));
}

} // namespace

TEST_CASE("turns at the canvas edge lose no cells (#744)") {
    MainWindow w;
    UndoStack* undo = w.document()->undoStack();
    const int cw = w.document()->canvas().width(), ch = w.document()->canvas().height();
    REQUIRE(ch < cw);

    SECTION("a strip on the bottom rows turned there and back") {
        selectStrip(w, 0, ch - 2);
        const int typed = undo->count();
        act(w, "rotateClockwise")->trigger();
        act(w, "rotateCounterClockwise")->trigger();
        act(w, "deselect")->trigger();
        checkStrip(w, 0, ch - 2);
        CHECK(undo->count() == typed);
    }
    SECTION("Select All and four turns") {
        write(w, 0, 0, QStringLiteral("L"));
        write(w, cw - 1, ch - 1, QStringLiteral("R"));
        write(w, cw - 1, 0, QStringLiteral("T"));
        write(w, ch + 3, 2, QStringLiteral("M"));
        const Canvas before = w.document()->canvas();
        const int typed = undo->count();
        act(w, "selectTool")->trigger();
        w.selectTool()->selectAll();
        for (int i = 0; i < 4; ++i)
            act(w, "rotateClockwise")->trigger();
        act(w, "deselect")->trigger();
        CHECK(w.document()->canvas() == before);
        CHECK(undo->count() == typed);
    }
    SECTION("a locked layer is the reason given first") {
        selectStrip(w, 0, ch - 2);
        w.document()->setLayerLocked(w.document()->activeLayer(), true);
        act(w, "rotateClockwise")->trigger();
        CHECK(w.statusBar()->currentMessage().contains(QStringLiteral("locked")));
        checkStrip(w, 0, ch - 2);
        CHECK(w.selectTool()->selection().bounds() == CellRect{0, ch - 2, 6, 2});
    }
    SECTION("flips keep the block where it is") {
        selectStrip(w, cw - 6, ch - 2);
        act(w, "flipHorizontal")->trigger();
        CHECK(row(w, cw - 6, ch - 2, 6) == QStringLiteral("fedcba"));
        act(w, "flipVertical")->trigger();
        CHECK(row(w, cw - 6, ch - 2, 6) == QStringLiteral("lkjihg"));
        CHECK(w.selectTool()->selection().bounds() == CellRect{cw - 6, ch - 2, 6, 2});
        act(w, "flipHorizontal")->trigger();
        act(w, "flipVertical")->trigger();
        checkStrip(w, cw - 6, ch - 2);
    }
    SECTION("a floating selection turns past the edge and back whole") {
        selectStrip(w, 0, ch - 3);
        const int typed = undo->count();
        w.selectTool()->moveBy(0, 1);
        REQUIRE(w.selectTool()->floating());
        act(w, "rotateClockwise")->trigger();
        CHECK(w.statusBar()->currentMessage() != kNoFit);
        REQUIRE(w.selectTool()->floating());
        CHECK(w.selectTool()->floatingBlock().width == 2);
        CHECK(w.selectTool()->floatingBlock().height == 6);
        CHECK(w.selectTool()->floatingBlock().at(0, 5).ch == U'l');  // off the canvas
        act(w, "rotateCounterClockwise")->trigger();
        act(w, "deselect")->trigger();
        checkStrip(w, 0, ch - 2);
        CHECK(undo->count() == typed + 1);
    }
}

TEST_CASE("Ctrl+Z after turns and a layer switch leaves the new layer's cells alone") {
    const bool fits = GENERATE(false, true);
    const bool half = GENERATE(false, true);
    INFO("fits " << fits << ", half " << half);
    MainWindow w;
    Document* doc = w.document();
    UndoStack* undo = doc->undoStack();
    const int y = fits ? 0 : doc->canvas().height() - 2;
    const auto layerRow = [&](int at) {
        QString s;
        for (int x = 0; x < 6; ++x) {
            const char32_t c = doc->layerCanvas().at(x, at).ch.codePoint().value();
            s += QString::fromUcs4(&c, 1);
        }
        return s;
    };
    const LayerId a = doc->activeLayer();
    const LayerId b = doc->addLayer(LayerKind::Cells);
    REQUIRE(doc->setActiveLayer(b));
    write(w, 0, y, QStringLiteral("ABCDEF"));
    write(w, 0, y + 1, QStringLiteral("GHIJKL"));
    REQUIRE(doc->setActiveLayer(a));
    selectStrip(w, 0, y);
    const int typed = undo->index();
    act(w, "rotateClockwise")->trigger();
    act(w, half ? "rotateClockwise" : "rotateCounterClockwise")->trigger();
    const int turned = undo->index();
    CHECK(turned == (fits ? typed + 2 : typed));
    REQUIRE(doc->setActiveLayer(b));
    act(w, "undo")->trigger();
    CHECK(undo->index() == turned - 1);
    CHECK_FALSE(w.selectTool()->floating());
    act(w, "deselect")->trigger();
    REQUIRE(doc->setActiveLayer(b));
    CHECK(layerRow(y) == QStringLiteral("ABCDEF"));
    CHECK(layerRow(y + 1) == QStringLiteral("GHIJKL"));
    undo->setIndex(typed);
    REQUIRE(doc->setActiveLayer(a));
    CHECK(layerRow(y) == QStringLiteral("abcdef"));
    CHECK(layerRow(y + 1) == QStringLiteral("ghijkl"));
}
