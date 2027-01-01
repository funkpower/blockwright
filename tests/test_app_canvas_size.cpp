// Format > Canvas Size... headless (PLAN §5, #397): the action, the dialog,
// the resize as one undo step that gives back the layers, the selection and
// the cursor, and the sizes it refuses. main() is in test_app.cpp.

#include "util.h"

#include "blockwright/canvas_size.h"
#include "blockwright/composite.h"
#include "blockwright/lint_rules.h"
#include "blockwright/steps.h"
#include "blockwright/text_source.h"

#include "canvas_size_dialog.h"
#include "canvas_view.h"
#include "document.h"
#include "irc_meter.h"
#include "main_window.h"
#include "message_box.h"
#include "replay.h"
#include "read_file.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAbstractButton>
#include <QBuffer>
#include <QImage>
#include <QInputMethodEvent>
#include <QAction>
#include <QApplication>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QThread>
#include <QSpinBox>
#include <QStatusBar>
#include <QTimer>
#include <QWheelEvent>
#include "undo_stack.h"

#include <algorithm>
#include <functional>
#include <vector>
#include <memory>

using namespace bw;

namespace {

QAction* action(MainWindow& w, const char* name) {
    auto* a = w.findChild<QAction*>(QString::fromLatin1(name));
    REQUIRE(a);
    return a;
}

// Fills in the dialog Format > Canvas Size... opens, then presses `button`.
void runDialog(MainWindow& w, const std::function<void(CanvasSizeDialog*)>& fill,
               QDialogButtonBox::StandardButton button = QDialogButtonBox::Ok) {
    bool ran = false;
    QTimer::singleShot(0, &w, [&] {
        auto* d = qobject_cast<CanvasSizeDialog*>(QApplication::activeModalWidget());
        REQUIRE(d);
        fill(d);
        ran = true;
        d->buttons()->button(button)->click();
    });
    action(w, "canvasSize")->trigger();
    CHECK(ran);
}

std::shared_ptr<const std::string> png(int w, int h) {
    QImage image(w, h, QImage::Format_RGB32);
    image.fill(Qt::red);
    QByteArray bytes;
    QBuffer out(&bytes);
    REQUIRE(out.open(QIODevice::WriteOnly));
    REQUIRE(image.save(&out, "PNG"));
    return std::make_shared<const std::string>(bytes.toStdString());
}

// A 10x6 canvas with marked cells, a canvas-sized ink layer moved to
// (2, 1), and a reference picture at (12, 20) canvas pixels, 40x32; the ink
// layer is active.
void paint(MainWindow& w) {
    QString error;
    REQUIRE(w.newCanvas(QSize(10, 6), true, &error));
    Document* doc = w.document();
    CellEdit e;
    for (int y = 0; y < 6; ++y)
        for (int x = 0; x < 10; ++x) {
            Cell c;
            c.ch = char32_t(U'a' + (x + 3 * y) % 26);
            c.fg = Color::indexed(std::uint8_t(1 + x % 15));
            e.changes.push_back({x, y, doc->canvas().at(x, y), c});
        }
    REQUIRE(doc->edit(e));
    const LayerId ink = doc->addLayer(LayerKind::Cells);
    REQUIRE(ink);
    LayerProperties props = doc->layers().find(ink)->props;
    props.x = 2;
    props.y = 1;
    REQUIRE(doc->setLayerProperties(ink, props, QStringLiteral("Move")));
    const LayerId ref = doc->addReferenceLayer(ReferenceImage{png(4, 4), 12, 20, 40, 32, 50});
    REQUIRE(ref);
    REQUIRE(doc->setActiveLayer(ink));
    REQUIRE(doc->layers().size() == 3);
    REQUIRE(doc->layers()[1].bounds() == CellRect{2, 1, 10, 6});
    REQUIRE(doc->layers()[2].props.kind == LayerKind::Reference);
    REQUIRE(doc->layers()[2].props.reference);
}

// The renderer draws the document's canvas at its size.
bool showsCanvas(MainWindow& w) {
    const Canvas& c = w.document()->canvas();
    const QSize cs = w.renderer().cellSize();
    return w.renderer().imageSize() == QSize(c.width() * cs.width(), c.height() * cs.height());
}

} // namespace

TEST_CASE("Canvas Size is one undo step that gives back the layers, selection and cursor") {
    MainWindow w;
    paint(w);
    Document* doc = w.document();
    CanvasView* view = w.canvasView();
    const LayerStack before = doc->layers();
    const Canvas shownBefore = doc->canvas();
    const int steps = doc->undoStack()->count();
    view->setSelection(Selection(CellRect{6, 3, 4, 3}));
    view->setCellCursor(Cursor{9, 5});
    const Selection selBefore = view->selection();
    const Cursor cursorBefore = view->cellCursor();

    // shrink to 7x4 at the bottom-right: 3 columns off the left, 2 rows off the top
    runDialog(w, [](CanvasSizeDialog* d) {
        d->widthBox()->setValue(7);
        d->heightBox()->setValue(4);
        d->setAnchor(Anchor::BottomRight);
    });
    CHECK(doc->undoStack()->count() == steps + 1);
    CHECK(doc->undoStack()->undoText() == QStringLiteral("Canvas Size"));
    CHECK(doc->isModified());
    const LayerStack after = doc->layers();
    CHECK(after == resizeCanvas(before, 7, 4, {-3, -2}, 8));
    CHECK(doc->canvas().width() == 7);
    CHECK(doc->canvas().height() == 4);
    CHECK(doc->canvas() == composite(after, {}));
    CHECK(doc->canvas().at(0, 0) == shownBefore.at(3, 2));
    // the ink layer only moved, by the shift, and the picture with it
    CHECK(after[1].bounds() == CellRect{-1, -1, 10, 6});
    REQUIRE(after[2].props.reference);
    CHECK(after[2].props.reference->x == 12 - 3 * 8);
    CHECK(after[2].props.reference->y == 20 - 2 * 16);
    CHECK(after[2].props.reference->width == 40);
    CHECK(view->selection() == Selection(CellRect{3, 1, 4, 3}));
    CHECK(view->cellCursor() == Cursor{6, 3});
    CHECK(showsCanvas(w));

    doc->undoStack()->undo();
    CHECK(doc->layers() == before);
    CHECK(doc->canvas() == shownBefore);
    CHECK(view->selection() == selBefore);
    CHECK(view->cellCursor() == cursorBefore);
    CHECK(showsCanvas(w));

    doc->undoStack()->redo();
    CHECK(doc->layers() == after);
    CHECK(view->selection() == Selection(CellRect{3, 1, 4, 3}));
    CHECK(view->cellCursor() == Cursor{6, 3});

    doc->undoStack()->undo();
    CHECK(doc->layers() == before);
}

TEST_CASE("ids given since a resize aren't given again after its undo") {
    // the round-1 review's repro
    MainWindow w;
    QString error;
    REQUIRE(w.newCanvas(QSize(10, 6), true, &error));
    Document* doc = w.document();
    REQUIRE(doc->layers().size() == 1);
    REQUIRE(doc->layers().nextId() == 2);
    REQUIRE(w.resizeCanvas(QSize(12, 6), Anchor::TopLeft, &error));
    CHECK(doc->addLayer(LayerKind::Cells) == 2);
    doc->undoStack()->undo();
    doc->undoStack()->undo();
    CHECK(doc->layers().width() == 10);
    CHECK(doc->layers().nextId() == 3);
    CHECK(doc->addLayer(LayerKind::Cells) == 3);

    // and through a redo of the resize
    doc->undoStack()->undo();
    REQUIRE(w.resizeCanvas(QSize(12, 6), Anchor::TopLeft, &error));
    CHECK(doc->addLayer(LayerKind::Cells) == 4);
    doc->undoStack()->undo();
    doc->undoStack()->undo();
    doc->undoStack()->redo();
    CHECK(doc->layers().width() == 12);
    CHECK(doc->layers().nextId() == 5);
    CHECK(doc->addLayer(LayerKind::Cells) == 5);
}

TEST_CASE("Crop to Selection is one undo step that gives back every layer, the selection and the cursor (#609)",
          "[crop]") {
    MainWindow w;
    paint(w);
    Document* doc = w.document();
    CanvasView* view = w.canvasView();
    // a canvas-sized pixels layer too, so the three kinds are there: the
    // full-canvas cells layer, the moved ink layer, the pixels layer, and
    // the reference picture
    REQUIRE(doc->addLayer(LayerKind::Pixels));
    const LayerStack before = doc->layers();
    const Canvas shownBefore = doc->canvas();
    const int steps = doc->undoStack()->count();
    view->setSelection(Selection(CellRect{3, 2, 5, 3}));
    view->setCellCursor(Cursor{4, 3});
    const Selection selBefore = view->selection();
    const Cursor cursorBefore = view->cellCursor();

    action(w, "cropToSelection")->trigger();

    CHECK(doc->undoStack()->count() == steps + 1);
    CHECK(doc->undoStack()->undoText() == QStringLiteral("Crop to Selection"));
    CHECK(doc->isModified());
    const LayerStack after = doc->layers();
    CHECK(after == cropCanvas(before, CellRect{3, 2, 5, 3}, 8));
    CHECK(doc->canvas().width() == 5);
    CHECK(doc->canvas().height() == 3);
    CHECK(doc->canvas() == composite(after, {}));
    CHECK(showsCanvas(w));
    // the canvas shows the selection's cells
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 5; ++x)
            CHECK(doc->canvas().at(x, y) == shownBefore.at(x + 3, y + 2));
    // the full-canvas layers are cut to the canvas; the ink layer only moved by (-3, -2)
    REQUIRE(after.size() == 4);
    // (bottom to top: background, ink, the new pixels layer, the picture)
    CHECK(after[0].bounds() == CellRect{0, 0, 5, 3});
    CHECK(after[2].props.kind == LayerKind::Pixels);
    CHECK(after[2].bounds() == CellRect{0, 0, 5, 3});
    CHECK(after[1].bounds() == CellRect{-1, -1, 10, 6});
    CHECK(after[1].cells == before[1].cells);
    REQUIRE(after[3].props.reference);
    CHECK(after[3].props.reference->x == 12 - 3 * 8);
    CHECK(after[3].props.reference->y == 20 - 2 * 16);
    // nothing is selected afterwards
    CHECK(view->selection().empty());
    CHECK_FALSE(action(w, "cropToSelection")->isEnabled());

    doc->undoStack()->undo();
    CHECK(doc->layers() == before);
    CHECK(doc->canvas() == shownBefore);
    CHECK(view->selection() == selBefore);
    CHECK(view->cellCursor() == cursorBefore);
    CHECK(showsCanvas(w));
    CHECK(action(w, "cropToSelection")->isEnabled());

    doc->undoStack()->redo();
    CHECK(doc->layers() == after);
    CHECK(view->selection().empty());
    CHECK(showsCanvas(w));
    doc->undoStack()->undo();
    CHECK(doc->layers() == before);
}

namespace {

// A 12x8 canvas whose bottom layer holds art at (3, 2), 6x4, blank round it;
// a canvas-sized cells layer moved to (2, 1) holding one mark at its (2, 1),
// which shows at (4, 2), inside the art; and a reference picture at (12, 20).
// The moved layer is active.
void paintMargins(MainWindow& w) {
    QString error;
    REQUIRE(w.newCanvas(QSize(12, 8), true, &error));
    Document* doc = w.document();
    CellEdit e;
    for (int y = 2; y < 6; ++y)
        for (int x = 3; x < 9; ++x) {
            Cell c;
            c.ch = char32_t(U'a' + (x + 3 * y) % 26);
            c.fg = Color::indexed(std::uint8_t(1 + x % 15));
            e.changes.push_back({x, y, doc->canvas().at(x, y), c});
        }
    REQUIRE(doc->edit(e));
    const LayerId ink = doc->addLayer(LayerKind::Cells);
    REQUIRE(ink);
    LayerProperties props = doc->layers().find(ink)->props;
    props.x = 2;
    props.y = 1;
    REQUIRE(doc->setLayerProperties(ink, props, QStringLiteral("Move")));
    REQUIRE(doc->setActiveLayer(ink));
    Cell mark;
    mark.ch = U'#';
    mark.fg = Color::indexed(Yellow);
    CellEdit m;
    m.changes.push_back({4, 2, doc->layerCanvas().at(4, 2), mark});
    REQUIRE(doc->edit(m));
    REQUIRE(doc->addReferenceLayer(ReferenceImage{png(4, 4), 12, 20, 40, 32, 50}));
    REQUIRE(doc->setActiveLayer(ink));
    REQUIRE(doc->canvas().at(4, 2).ch == Glyph(U'#'));
}

std::size_t blankEdgeRows(const Canvas& c) {
    std::size_t n = 0;
    for (const lint::Finding& f : lint::checkRules(c))
        n += f.kind == lint::Finding::Kind::BlankEdgeRows;
    return n;
}

} // namespace

TEST_CASE("Trim is one undo step that cuts every blank edge and gives back the layers, selection and cursor (#610)",
          "[trim]") {
    MainWindow w;
    paintMargins(w);
    Document* doc = w.document();
    CanvasView* view = w.canvasView();
    const LayerStack before = doc->layers();
    const Canvas shownBefore = doc->canvas();
    REQUIRE(blankEdgeRows(shownBefore) == 2);
    const int steps = doc->undoStack()->count();
    view->setSelection(Selection(CellRect{4, 3, 2, 2}));
    view->setCellCursor(Cursor{5, 4});
    const Selection selBefore = view->selection();
    const Cursor cursorBefore = view->cellCursor();

    action(w, "trim")->trigger();

    CHECK(doc->undoStack()->count() == steps + 1);
    CHECK(doc->undoStack()->undoText() == QStringLiteral("Trim"));
    CHECK(w.statusBar()->currentMessage() == QStringLiteral("Trimmed to 6 x 4"));
    const LayerStack after = doc->layers();
    CHECK(after == cropCanvas(before, CellRect{3, 2, 6, 4}, 8));
    CHECK(doc->canvas().width() == 6);
    CHECK(doc->canvas().height() == 4);
    CHECK(showsCanvas(w));
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 6; ++x)
            CHECK(doc->canvas().at(x, y) == shownBefore.at(x + 3, y + 2));
    // the bottom layer is cut; the moved layer and the picture only move by (-3, -2)
    REQUIRE(after.size() == 3);
    CHECK(after[0].bounds() == CellRect{0, 0, 6, 4});
    CHECK(after[1].bounds() == CellRect{-1, -1, 12, 8});
    CHECK(after[1].cells == before[1].cells);
    REQUIRE(after[2].props.reference);
    CHECK(after[2].props.reference->x == 12 - 3 * 8);
    CHECK(after[2].props.reference->y == 20 - 2 * 16);
    // the selection and cursor move with the cells
    CHECK(view->selection() == Selection(CellRect{1, 1, 2, 2}));
    CHECK(view->cellCursor().x == 2);
    CHECK(view->cellCursor().y == 2);
    CHECK(blankEdgeRows(doc->canvas()) == 0);

    doc->undoStack()->undo();
    CHECK(doc->layers() == before);
    CHECK(doc->canvas() == shownBefore);
    CHECK(view->selection() == selBefore);
    CHECK(view->cellCursor() == cursorBefore);
    CHECK(showsCanvas(w));
    doc->undoStack()->redo();
    CHECK(doc->layers() == after);
    doc->undoStack()->undo();
    CHECK(doc->layers() == before);
}
