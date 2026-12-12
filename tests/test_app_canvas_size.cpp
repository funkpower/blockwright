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

QMenu* menuNamed(MainWindow& w, const QString& title) {
    for (QAction* m : w.menuBar()->actions())
        if (m->menu() && m->text().remove(QLatin1Char('&')) == title)
            return m->menu();
    return nullptr;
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

TEST_CASE("Format > Canvas Size... sits above Target with no default key") {
    MainWindow w;
    QAction* size = action(w, "canvasSize");
    QMenu* format = menuNamed(w, QStringLiteral("Format"));
    REQUIRE(format);
    const QList<QAction*> items = format->actions();
    const qsizetype at = items.indexOf(size);
    REQUIRE(at >= 0);
    CHECK(size->text() == QStringLiteral("Canvas &Size..."));
    CHECK(size->shortcut().isEmpty());
    // Crop to Selection (#609) and Trim (#610) follow it, then the separator above Target
    REQUIRE(at + 3 < items.size());
    CHECK(items[at + 1] == action(w, "cropToSelection"));
    CHECK(items[at + 2] == action(w, "trim"));
    CHECK(items[at + 3]->isSeparator());
}

TEST_CASE("the Canvas Size dialog holds File > New's limits and says what each side gets") {
    CanvasSizeDialog d(QSize(80, 25));
    CHECK(d.windowTitle() == QStringLiteral("Canvas Size"));
    CHECK(d.widthBox()->minimum() == 1);
    CHECK(d.widthBox()->maximum() == kMaxColumns);
    CHECK(d.heightBox()->minimum() == 1);
    CHECK(d.heightBox()->maximum() == kMaxRows);
    CHECK(d.canvasSize() == QSize(80, 25));
    CHECK(d.anchor() == Anchor::TopLeft);
    CHECK(d.anchorButton(Anchor::TopLeft)->isChecked());
    CHECK(d.summary()->text() == QStringLiteral("No change"));

    d.widthBox()->setValue(85);
    CHECK(d.summary()->text() == QStringLiteral("5 columns added on the right"));
    d.anchorButton(Anchor::Centre)->click();
    CHECK(d.anchor() == Anchor::Centre);
    CHECK_FALSE(d.anchorButton(Anchor::TopLeft)->isChecked());
    CHECK(d.summary()->text() == QStringLiteral("2 columns added on the left; 3 columns added on the right"));
    d.heightBox()->setValue(24);
    CHECK(d.summary()->text() ==
          QStringLiteral("2 columns added on the left; 3 columns added on the right; 1 row cut at the bottom"));
    d.anchorButton(Anchor::BottomRight)->click();
    CHECK(d.summary()->text() == QStringLiteral("5 columns added on the left; 1 row cut at the top"));

    // each anchor has its name and a button of its own
    for (int i = 0; i < 9; ++i) {
        QAbstractButton* b = d.anchorButton(Anchor(i));
        CHECK(b->objectName() == QStringLiteral("anchor-%1").arg(QString::fromLatin1(anchorName(Anchor(i)))));
        CHECK_FALSE(b->accessibleName().isEmpty());
        b->click();
        CHECK(d.anchor() == Anchor(i));
    }
    CHECK(canvasSizeSummary(QSize(80, 25), QSize(79, 26), Anchor::TopLeft) ==
          QStringLiteral("1 column cut on the right; 1 row added at the bottom"));
}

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

TEST_CASE("growing at the centre keeps every cell and moves the selection") {
    MainWindow w;
    paint(w);
    Document* doc = w.document();
    CanvasView* view = w.canvasView();
    const Canvas shownBefore = doc->canvas();
    view->setSelection(Selection(CellRect{0, 0, 10, 6}));
    QString error;
    REQUIRE(w.resizeCanvas(QSize(15, 9), Anchor::Centre, &error));
    CHECK(doc->canvas().width() == 15);
    for (int y = 0; y < 6; ++y)
        for (int x = 0; x < 10; ++x)
            CHECK(doc->canvas().at(x + 2, y + 1) == shownBefore.at(x, y));
    CHECK(doc->canvas().at(0, 0) == Cell{});
    CHECK(doc->canvas().at(14, 8) == Cell{});
    CHECK(view->selection() == Selection(CellRect{2, 1, 10, 6}));
}

TEST_CASE("a selection the resize cuts off goes, and the cursor stays on the canvas") {
    MainWindow w;
    paint(w);
    CanvasView* view = w.canvasView();
    view->setSelection(Selection(CellRect{8, 4, 2, 2}));
    view->setCellCursor(Cursor{9, 5});
    QString error;
    REQUIRE(w.resizeCanvas(QSize(5, 3), Anchor::TopLeft, &error));
    CHECK(view->selection().empty());
    CHECK(view->cellCursor() == Cursor{4, 2});
    w.document()->undoStack()->undo();
    CHECK(view->selection() == Selection(CellRect{8, 4, 2, 2}));
    CHECK(view->cellCursor() == Cursor{9, 5});
}

TEST_CASE("the same size, Cancel and sizes past the limits change nothing") {
    MainWindow w;
    paint(w);
    Document* doc = w.document();
    const LayerStack before = doc->layers();
    const int steps = doc->undoStack()->count();

    QString error;
    CHECK(w.resizeCanvas(QSize(10, 6), Anchor::Centre, &error));
    CHECK(doc->undoStack()->count() == steps);

    runDialog(w, [](CanvasSizeDialog* d) { d->widthBox()->setValue(40); }, QDialogButtonBox::Cancel);
    CHECK(doc->undoStack()->count() == steps);

    for (QSize s : {QSize(0, 6), QSize(kMaxColumns + 1, 6), QSize(10, kMaxRows + 1)}) {
        error.clear();
        CHECK_FALSE(w.resizeCanvas(s, Anchor::TopLeft, &error));
        CHECK(error == QStringLiteral("a canvas is 1 to 400 columns wide and 1 to 5000 rows high"));
    }
    CHECK(doc->layers() == before);
    CHECK(doc->undoStack()->count() == steps);
    CHECK(showsCanvas(w));
}

TEST_CASE("a canvas too large to display at 9 px is refused and the old one stays shown") {
    MainWindow w;
    QString error;
    REQUIRE(w.newCanvas(QSize(80, 25), true, &error));
    action(w, "ninePx")->trigger();
    REQUIRE(w.renderer().cellSize().width() == 9);
    Document* doc = w.document();
    const int steps = doc->undoStack()->count();
    error.clear();
    CHECK_FALSE(w.resizeCanvas(QSize(kMaxColumns, kMaxRows), Anchor::TopLeft, &error));
    CHECK(error == QStringLiteral("the canvas is too large to display"));
    CHECK(doc->undoStack()->count() == steps);
    CHECK(doc->canvas().width() == 80);
    CHECK(showsCanvas(w));

    // at 8 px it fits
    action(w, "ninePx")->trigger();
    REQUIRE(w.renderer().cellSize().width() == 8);
    REQUIRE(w.resizeCanvas(QSize(kMaxColumns, kMaxRows), Anchor::TopLeft, &error));
    CHECK(doc->canvas().width() == kMaxColumns);
    CHECK(doc->canvas().height() == kMaxRows);
    CHECK(showsCanvas(w));
}

TEST_CASE("the dialog's refusal is told in a message box") {
    // titled as a Mac shows it (its title its text) and as other systems do
    const bool headings = GENERATE(false, true);
    const bool platform = headingBoxes();
    useHeadingBoxes(headings);
    const auto restore = qScopeGuard([&] { useHeadingBoxes(platform); });
    MainWindow w;
    QString error;
    REQUIRE(w.newCanvas(QSize(80, 25), true, &error));
    action(w, "ninePx")->trigger();
    bool told = false;
    QString title, text, shownText;
    // the message box opens once the dialog closes
    QTimer::singleShot(0, &w, [&] {
        auto* d = qobject_cast<CanvasSizeDialog*>(QApplication::activeModalWidget());
        REQUIRE(d);
        d->widthBox()->setValue(kMaxColumns);
        d->heightBox()->setValue(kMaxRows);
        QTimer::singleShot(0, &w, [&] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                told = true;
                title = boxTitle(box);
                text = boxText(box);
                shownText = box->text();
                box->button(QMessageBox::Ok)->click();
            }
        });
        d->buttons()->button(QDialogButtonBox::Ok)->click();
    });
    action(w, "canvasSize")->trigger();
    CHECK(told);
#ifdef Q_OS_MACOS
    // a Mac's QMessageBox sets no window title, so without headings there is none
    CHECK(title == (headings ? QStringLiteral("Canvas Size") : QString()));
#else
    CHECK(title == QStringLiteral("Canvas Size"));
#endif
    CHECK(text == QStringLiteral("The canvas can't be made that size: the canvas is too large to display."));
    CHECK(shownText == (headings ? title : text));
    CHECK(w.document()->canvas().width() == 80);
}

TEST_CASE("the IRC meter measures the rows where the resize put them") {
    MainWindow w;
    QString error;
    REQUIRE(w.newCanvas(QSize(10, 6), true, &error));
    // row y holds y + 1 letters, so each row's line is its own length
    CellEdit e;
    for (int y = 0; y < 6; ++y)
        for (int x = 0; x <= y; ++x) {
            Cell c;
            c.ch = U'x';
            e.changes.push_back({x, y, w.document()->canvas().at(x, y), c});
        }
    REQUIRE(w.document()->edit(e));
    IrcMeter* meter = w.ircMeter();
    std::vector<std::size_t> before;
    for (int y = 0; y < 6; ++y)
        before.push_back(meter->bytes(y));
    REQUIRE(before[0] != before[5]);
    // 3 rows added at the top
    REQUIRE(w.resizeCanvas(QSize(10, 9), Anchor::Bottom, &error));
    QApplication::processEvents();
    for (int y = 0; y < 6; ++y)
        CHECK(meter->bytes(y + 3) == before[std::size_t(y)]);
    w.document()->undoStack()->undo();
    QApplication::processEvents();
    for (int y = 0; y < 6; ++y)
        CHECK(meter->bytes(y) == before[std::size_t(y)]);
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

TEST_CASE("a cursor past the end of its row stays so while its cell is still the row's last") {
    // the round-1 review's repro: "ae" on a two-column row
    MainWindow w;
    QString error;
    REQUIRE(w.newCanvas(QSize(2, 1), true, &error));
    Document* doc = w.document();
    CellEdit e;
    for (int x = 0; x < 2; ++x) {
        Cell c;
        c.ch = char32_t(x == 0 ? U'a' : U'e');
        e.changes.push_back({x, 0, doc->canvas().at(x, 0), c});
    }
    REQUIRE(doc->edit(e));
    CanvasView* view = w.canvasView();
    view->setCellCursor(Cursor{1, 0, true});
    REQUIRE(view->cellCursor() == Cursor{1, 0, true});

    REQUIRE(w.resizeCanvas(QSize(2, 3), Anchor::TopLeft, &error));
    CHECK(view->cellCursor() == Cursor{1, 0, true});
    doc->undoStack()->undo();
    CHECK(view->cellCursor() == Cursor{1, 0, true});
    doc->undoStack()->redo();
    CHECK(view->cellCursor() == Cursor{1, 0, true});
    doc->undoStack()->undo();

    // moved by the shift, still the row's last
    REQUIRE(w.resizeCanvas(QSize(4, 1), Anchor::Right, &error));
    CHECK(view->cellCursor() == Cursor{3, 0, true});
    doc->undoStack()->undo();
    CHECK(view->cellCursor() == Cursor{1, 0, true});

    // a column after it: no longer the row's end
    REQUIRE(w.resizeCanvas(QSize(3, 1), Anchor::TopLeft, &error));
    CHECK(view->cellCursor() == Cursor{1, 0, false});
    doc->undoStack()->undo();
    CHECK(view->cellCursor() == Cursor{1, 0, true});

    // clamped onto the canvas: not past the end of anything
    view->setCellCursor(Cursor{1, 0, true});
    REQUIRE(w.resizeCanvas(QSize(1, 1), Anchor::TopLeft, &error));
    CHECK(view->cellCursor() == Cursor{0, 0, false});
}

TEST_CASE("a resize never leaves the cursor on a continuation") {
    // the round-1 review's repro: a 6x1 canvas, the active layer moved to
    // (1, 0) holding a wide pair on its first two cells, the cursor on its lead
    MainWindow w;
    QString error;
    REQUIRE(w.newCanvas(QSize(6, 1), true, &error));
    Document* doc = w.document();
    REQUIRE(doc->setTarget(Target::Irc));
    const LayerId ink = doc->addLayer(LayerKind::Cells);
    REQUIRE(ink);
    CellEdit e;
    Cell lead, cont;
    lead.ch = U'中';
    cont.ch = Glyph::continuation();
    e.changes.push_back({0, 0, doc->layerCanvas().at(0, 0), lead});
    e.changes.push_back({1, 0, doc->layerCanvas().at(1, 0), cont});
    REQUIRE(doc->edit(e));
    LayerProperties props = doc->layers().find(ink)->props;
    props.x = 1;
    REQUIRE(doc->setLayerProperties(ink, props, QStringLiteral("Move")));
    REQUIRE(doc->layerCanvas().at(2, 0).ch.isContinuation());
    CanvasView* view = w.canvasView();
    view->setCellCursor(Cursor{1, 0});
    REQUIRE(view->cellCursor() == Cursor{1, 0});

    // 4x1 at the right: the layer goes to (-1, 0), its pair kept
    REQUIRE(w.resizeCanvas(QSize(4, 1), Anchor::Right, &error));
    REQUIRE(doc->layers().find(ink)->bounds().x == -1);
    REQUIRE(doc->layerCanvas().at(0, 0).ch.isContinuation());
    const Cursor c = view->cellCursor();
    CHECK_FALSE(doc->layerCanvas().at(c.x, c.y).ch.isContinuation());
    CHECK(c == Cursor{1, 0});
    // a mark typed there has no character before it to join, and the pair
    // is kept (the round-2 review's repro)
    const Canvas kept = doc->layers().find(ink)->cells;
    const int steps = doc->undoStack()->count();
    QInputMethodEvent mark;
    mark.setCommitString(QString(QChar(0x0301)));
    QApplication::sendEvent(view, &mark);
    CHECK(doc->layers().find(ink)->cells == kept);
    CHECK(doc->undoStack()->count() == steps);
    doc->undoStack()->undo();
    CHECK(view->cellCursor() == Cursor{1, 0});
    doc->undoStack()->redo();
    CHECK(view->cellCursor() == Cursor{1, 0});
}

TEST_CASE("on a one-column canvas a continuation is the only cell, and a mark there is refused") {
    // the round-2 review's repro: 3x1, the pair's layer at (1, 0), resized
    // to 1x1 at the right, so the continuation is the row's one cell
    MainWindow w;
    QString error;
    REQUIRE(w.newCanvas(QSize(3, 1), true, &error));
    Document* doc = w.document();
    REQUIRE(doc->setTarget(Target::Irc));
    const LayerId ink = doc->addLayer(LayerKind::Cells);
    REQUIRE(ink);
    CellEdit e;
    Cell lead, cont;
    lead.ch = U'\u4E2D';
    cont.ch = Glyph::continuation();
    e.changes.push_back({0, 0, doc->layerCanvas().at(0, 0), lead});
    e.changes.push_back({1, 0, doc->layerCanvas().at(1, 0), cont});
    REQUIRE(doc->edit(e));
    LayerProperties props = doc->layers().find(ink)->props;
    props.x = 1;
    REQUIRE(doc->setLayerProperties(ink, props, QStringLiteral("Move")));
    CanvasView* view = w.canvasView();
    view->setCellCursor(Cursor{1, 0});
    REQUIRE(w.resizeCanvas(QSize(1, 1), Anchor::Right, &error));
    REQUIRE(doc->layerCanvas().at(0, 0).ch.isContinuation());
    CHECK(view->cellCursor() == Cursor{0, 0});
    // shown as a space (PLAN §16)
    CHECK(doc->canvas().at(0, 0).ch == Glyph(U' '));
    const Canvas kept = doc->layers().find(ink)->cells;
    const int steps = doc->undoStack()->count();
    for (const Cursor at : {Cursor{0, 0}, Cursor{0, 0, true}}) {
        view->setCellCursor(at);
        QInputMethodEvent mark;
        mark.setCommitString(QString(QChar(0x0301)));
        QApplication::sendEvent(view, &mark);
        CHECK(doc->layers().find(ink)->cells == kept);
        CHECK(doc->undoStack()->count() == steps);
    }
}

TEST_CASE("the view keeps its scroll through a resize unless the resize moves the cursor out of sight") {
    // the round-1 review's repro: an 80x100 canvas scrolled to the bottom
    MainWindow w;
    w.resize(640, 480);
    w.show();
    QString error;
    REQUIRE(w.newCanvas(QSize(80, 100), true, &error));
    Document* doc = w.document();
    CanvasView* view = w.canvasView();
    auto* scroll = qobject_cast<QScrollArea*>(view->parentWidget()->parentWidget());
    REQUIRE(scroll);
    QScrollBar* bar = scroll->verticalScrollBar();
    const auto cursorShown = [&] {
        const QRect r = view->cellRect(view->cellCursor());
        const QRect onScreen(view->mapTo(scroll->viewport(), r.topLeft()), r.size());
        return scroll->viewport()->rect().contains(onScreen);
    };
    QApplication::processEvents();

    // the cursor on the bottom row, in view: the resize keeps the scroll
    view->setCellCursor(Cursor{0, 99});
    bar->setValue(bar->maximum());
    QApplication::processEvents();
    REQUIRE(bar->value() > 0);
    REQUIRE(cursorShown());
    const int kept = bar->value();
    REQUIRE(w.resizeCanvas(QSize(80, 102), Anchor::TopLeft, &error));
    QApplication::processEvents();
    CHECK(view->cellCursor() == Cursor{0, 99});
    CHECK(bar->value() == kept);
    CHECK(cursorShown());
    doc->undoStack()->undo();
    QApplication::processEvents();

    // the cursor at the top, the view at the bottom, and the resize leaves
    // the cursor's cell where it was: the scroll is kept, the cursor out of
    // view as it was (the round-2 review's case)
    view->setCellCursor(Cursor{0, 0});
    bar->setValue(bar->maximum());
    QApplication::processEvents();
    REQUIRE_FALSE(cursorShown());
    const int away = bar->value();
    REQUIRE(w.resizeCanvas(QSize(80, 102), Anchor::TopLeft, &error));
    QApplication::processEvents();
    CHECK(view->cellCursor() == Cursor{0, 0});
    CHECK(bar->value() == away);
    CHECK_FALSE(cursorShown());
    doc->undoStack()->undo();
    QApplication::processEvents();

    // the same with the cursor past the end of its row: refitting the view
    // to the new size doesn't drop the past-the-end mark on the way, which
    // would count as a move and scroll to it (the round-3 review's case)
    view->setCellCursor(Cursor{79, 0, true});
    bar->setValue(bar->maximum());
    QApplication::processEvents();
    REQUIRE(view->cellCursor() == Cursor{79, 0, true});
    REQUIRE_FALSE(cursorShown());
    REQUIRE(bar->value() == away);
    REQUIRE(w.resizeCanvas(QSize(80, 102), Anchor::TopLeft, &error));
    QApplication::processEvents();
    CHECK(view->cellCursor() == Cursor{79, 0, true});
    CHECK(bar->value() == away);
    CHECK_FALSE(cursorShown());
    doc->undoStack()->undo();
    QApplication::processEvents();
    CHECK(view->cellCursor() == Cursor{79, 0, true});
    CHECK(bar->value() == away);
    doc->undoStack()->redo();
    QApplication::processEvents();
    CHECK(view->cellCursor() == Cursor{79, 0, true});
    CHECK(bar->value() == away);
    doc->undoStack()->undo();
    QApplication::processEvents();

    // the resize moves the cursor's cell: the view follows it
    view->setCellCursor(Cursor{0, 0});
    bar->setValue(bar->maximum());
    QApplication::processEvents();
    REQUIRE_FALSE(cursorShown());
    REQUIRE(w.resizeCanvas(QSize(80, 102), Anchor::Bottom, &error));
    QApplication::processEvents();
    CHECK(view->cellCursor() == Cursor{0, 2});
    CHECK(cursorShown());
    doc->undoStack()->undo();
    QApplication::processEvents();
    CHECK(view->cellCursor() == Cursor{0, 0});
    CHECK(cursorShown());
}

TEST_CASE("a resize judges an unchanged cursor on the active layer's cells, as the view's cursor does") {
    // the round-4 review's repro: the active layer's wide pair ends row 0,
    // so the cursor past it is past the end, but in the composite a layer
    // above covers the continuation and the lead shows as a space; a
    // resize that leaves the cell in place keeps the cursor and the scroll
    MainWindow w;
    w.resize(640, 480);
    w.show();
    QString error;
    REQUIRE(w.newCanvas(QSize(80, 100), true, &error));
    Document* doc = w.document();
    REQUIRE(doc->setTarget(Target::Irc));
    const LayerId bottom = doc->activeLayer();
    REQUIRE(bottom);
    CellEdit pair;
    Cell lead, cont;
    lead.ch = U'中';
    cont.ch = Glyph::continuation();
    pair.changes.push_back({78, 0, doc->layerCanvas().at(78, 0), lead});
    pair.changes.push_back({79, 0, doc->layerCanvas().at(79, 0), cont});
    REQUIRE(doc->edit(pair));
    const LayerId top = doc->addLayer(LayerKind::Cells);
    REQUIRE(top);
    REQUIRE(doc->setActiveLayer(top));
    CellEdit cover;
    Cell x;
    x.ch = U'X';
    cover.changes.push_back({79, 0, doc->layerCanvas().at(79, 0), x});
    REQUIRE(doc->edit(cover));
    REQUIRE(doc->setActiveLayer(bottom));
    REQUIRE(atRowEnd(doc->layerCanvas(), Cursor{78, 0}));
    REQUIRE_FALSE(atRowEnd(doc->canvas(), Cursor{78, 0}));

    CanvasView* view = w.canvasView();
    auto* scroll = qobject_cast<QScrollArea*>(view->parentWidget()->parentWidget());
    REQUIRE(scroll);
    QScrollBar* bar = scroll->verticalScrollBar();
    QApplication::processEvents();
    view->setCellCursor(Cursor{78, 0, true});
    REQUIRE(view->cellCursor() == Cursor{78, 0, true});
    bar->setValue(bar->maximum());
    QApplication::processEvents();
    const int away = bar->value();
    REQUIRE(away > 0);
    int moves = 0;
    QObject::connect(view, &CanvasView::cursorMoved, view, [&] { ++moves; });

    REQUIRE(w.resizeCanvas(QSize(80, 102), Anchor::TopLeft, &error));
    QApplication::processEvents();
    CHECK(view->cellCursor() == Cursor{78, 0, true});
    CHECK(bar->value() == away);
    doc->undoStack()->undo();
    QApplication::processEvents();
    CHECK(view->cellCursor() == Cursor{78, 0, true});
    CHECK(bar->value() == away);
    doc->undoStack()->redo();
    QApplication::processEvents();
    CHECK(view->cellCursor() == Cursor{78, 0, true});
    CHECK(bar->value() == away);
    CHECK(moves == 0);
}

TEST_CASE("a steps file's canvasSize step gives what the dialog gives, at every anchor, growing and shrinking (#420)",
          "[canvasSize][replay]") {
    constexpr Anchor kAnchors[] = {Anchor::TopLeft,    Anchor::Top,    Anchor::TopRight,
                                   Anchor::Left,       Anchor::Centre, Anchor::Right,
                                   Anchor::BottomLeft, Anchor::Bottom, Anchor::BottomRight};
    const QSize sizes[] = {QSize(15, 9), QSize(7, 4), QSize(13, 3)};
    for (const bool nine : {false, true})
        for (const QSize size : sizes)
            for (const Anchor anchor : kAnchors) {
                INFO((nine ? "9 px, " : "8 px, ") << size.width() << "x" << size.height() << " at "
                                                  << anchorName(anchor));
                MainWindow w;
                paint(w);
                if (nine)
                    action(w, "ninePx")->trigger();
                Document* doc = w.document();
                // a canvas-sized pixels layer follows the canvas; a text layer moves
                REQUIRE(doc->addLayer(LayerKind::Pixels));
                TextSource text;
                text.text = U"C";
                text.face.name = "mini";
                REQUIRE(doc->addTextLayer(text, 3, 2));
                const project::Project start = doc->project();
                w.canvasView()->setSelection(Selection(CellRect{6, 3, 4, 3}));

                QString error;
                REQUIRE(w.resizeCanvas(size, anchor, &error));

                const steps::Script s = steps::parse(
                    R"({"version": 1, "start": {"blank": [1, 1]}, "steps": [
                        {"name": "box", "action": "select", "rect": [6, 3, 9, 5]},
                        {"name": "resize", "action": "canvasSize", "size": [)" +
                    std::to_string(size.width()) + ", " + std::to_string(size.height()) + R"(], "anchor": ")" +
                    std::string(anchorName(anchor)) + R"("}]})");
                Selection replayedSelection;
                const auto out = bwcli::replay::run(s, start, [&](const bwcli::replay::Moment& m) {
                    if (!m.before && m.step.name == "resize")
                        replayedSelection = m.selection;
                });
                REQUIRE(out.captures.size() == 2);
                const project::Project& resized = out.captures[1].project;
                CHECK(resized.layers == doc->layers());
                CHECK(resized.sauce == doc->project().sauce);
                CHECK(replayedSelection == w.canvasView()->selection());
            }
}

TEST_CASE("a steps file's canvasSize step keeps the symmetry centre where the view keeps it (#420 review)",
          "[canvasSize][replay]") {
    constexpr Anchor kAnchors[] = {Anchor::TopLeft, Anchor::Centre, Anchor::BottomRight};
    const QSize sizes[] = {QSize(5, 3), QSize(9, 5), QSize(16, 9)};
    for (const QSize size : sizes)
        for (const Anchor anchor : kAnchors) {
            INFO(size.width() << "x" << size.height() << " at " << anchorName(anchor));
            MainWindow w;
            paint(w);
            w.canvasView()->setSymmetry(Symmetry{SymmetryMode::Radial, 2, std::pair{8, 4}});
            const project::Project start = w.document()->project();
            QString error;
            REQUIRE(w.resizeCanvas(size, anchor, &error));

            const steps::Script s = steps::parse(
                R"({"version": 1, "start": {"blank": [1, 1]}, "steps": [
                    {"name": "sym", "action": "glyph", "symmetry": {"mode": "radial", "folds": 2, "centre": [8, 4]}},
                    {"name": "resize", "action": "canvasSize", "size": [)" +
                std::to_string(size.width()) + ", " + std::to_string(size.height()) + R"(], "anchor": ")" +
                std::string(anchorName(anchor)) + R"("}]})");
            std::optional<std::pair<int, int>> centre;
            bwcli::replay::run(s, start, [&](const bwcli::replay::Moment& m) {
                if (!m.before && m.step.name == "resize")
                    centre = m.settings.symmetry.centre;
            });
            REQUIRE(w.canvasView()->symmetryChoice().centre);
            CHECK(centre == w.canvasView()->symmetryChoice().centre);
        }
}

TEST_CASE("Format > Crop to Selection sits below Canvas Size... with no key, off until something is selected (#609)",
          "[crop]") {
    MainWindow w;
    QAction* crop = action(w, "cropToSelection");
    QMenu* format = menuNamed(w, QStringLiteral("Format"));
    REQUIRE(format);
    const QList<QAction*> items = format->actions();
    const qsizetype at = items.indexOf(action(w, "canvasSize"));
    REQUIRE(at >= 0);
    REQUIRE(at + 1 < items.size());
    CHECK(items[at + 1] == crop);
    CHECK(crop->text() == QStringLiteral("&Crop to Selection"));
    CHECK(crop->shortcut().isEmpty());

    CHECK_FALSE(crop->isEnabled());
    w.canvasView()->setSelection(Selection(CellRect{1, 1, 3, 2}));
    CHECK(crop->isEnabled());
    w.canvasView()->setSelection(Selection());
    CHECK_FALSE(crop->isEnabled());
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

TEST_CASE("Crop to Selection with the whole canvas selected pushes no step (#609)", "[crop]") {
    MainWindow w;
    paint(w);
    Document* doc = w.document();
    const LayerStack before = doc->layers();
    const int steps = doc->undoStack()->count();
    w.canvasView()->setSelection(Selection(CellRect{0, 0, 10, 6}));
    action(w, "cropToSelection")->trigger();
    CHECK(doc->undoStack()->count() == steps);
    CHECK(doc->layers() == before);
}

TEST_CASE("Crop to Selection with nothing selected is refused and changes nothing (#609)", "[crop]") {
    MainWindow w;
    paint(w);
    Document* doc = w.document();
    const LayerStack before = doc->layers();
    const int steps = doc->undoStack()->count();
    QString error;
    CHECK_FALSE(w.cropCanvas(&error));
    CHECK(error == QStringLiteral("nothing is selected"));
    CHECK(doc->undoStack()->count() == steps);
    CHECK(doc->layers() == before);
}

TEST_CASE("a steps file's cropToSelection step gives what the menu gives (#609)", "[crop][replay]") {
    MainWindow w;
    paint(w);
    Document* doc = w.document();
    REQUIRE(doc->addLayer(LayerKind::Pixels));
    const project::Project start = doc->project();
    w.canvasView()->setSelection(Selection(CellRect{3, 2, 5, 3}));
    QString error;
    REQUIRE(w.cropCanvas(&error));

    const steps::Script s = steps::parse(
        R"({"version": 1, "start": {"blank": [1, 1]}, "steps": [
            {"name": "box", "action": "select", "rect": [3, 2, 7, 4]},
            {"name": "crop", "action": "cropToSelection"}]})");
    Selection after = Selection(CellRect{0, 0, 1, 1});
    const auto out = bwcli::replay::run(s, start, [&](const bwcli::replay::Moment& m) {
        if (!m.before && m.step.name == "crop")
            after = m.selection;
    });
    REQUIRE(out.captures.size() == 2);
    CHECK(out.captures[1].project.layers == doc->layers());
    CHECK(after.empty());
}

TEST_CASE("a cropToSelection step with nothing selected is refused, naming the step (#609)", "[crop][replay]") {
    MainWindow w;
    paint(w);
    const steps::Script s = steps::parse(
        R"({"version": 1, "start": {"blank": [1, 1]}, "steps": [
            {"name": "trim-it", "action": "cropToSelection"}]})");
    try {
        bwcli::replay::run(s, w.document()->project());
        FAIL("the step was not refused");
    } catch (const bwcli::Failure& f) {
        CHECK(f.message.find("trim-it") != std::string::npos);
        CHECK(f.message.find("needs a selection") != std::string::npos);
    }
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

TEST_CASE("Format > Trim sits below Crop to Selection with no key, always enabled (#610)", "[trim]") {
    MainWindow w;
    QAction* trim = action(w, "trim");
    QMenu* format = menuNamed(w, QStringLiteral("Format"));
    REQUIRE(format);
    const QList<QAction*> items = format->actions();
    const qsizetype at = items.indexOf(action(w, "cropToSelection"));
    REQUIRE(at >= 0);
    REQUIRE(at + 1 < items.size());
    CHECK(items[at + 1] == trim);
    CHECK(trim->text() == QStringLiteral("T&rim"));
    CHECK(trim->shortcut().isEmpty());
    CHECK(trim->isEnabled());
}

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

TEST_CASE("Trim with no blank edge pushes no step and says so (#610)", "[trim]") {
    MainWindow w;
    paint(w);  // every cell drawn
    Document* doc = w.document();
    const LayerStack before = doc->layers();
    const int steps = doc->undoStack()->count();
    action(w, "trim")->trigger();
    CHECK(doc->undoStack()->count() == steps);
    CHECK(doc->layers() == before);
    CHECK(w.statusBar()->currentMessage() == QStringLiteral("Nothing to trim: no edge is blank"));

    // and a second Trim after one has nothing left to cut
    MainWindow m;
    paintMargins(m);
    action(m, "trim")->trigger();
    const int once = m.document()->undoStack()->count();
    action(m, "trim")->trigger();
    CHECK(m.document()->undoStack()->count() == once);
    CHECK(m.statusBar()->currentMessage() == QStringLiteral("Nothing to trim: no edge is blank"));
}

TEST_CASE("Trim leaves an all-blank canvas as it is and says so (#610)", "[trim]") {
    MainWindow w;
    QString error;
    REQUIRE(w.newCanvas(QSize(10, 6), true, &error));
    Document* doc = w.document();
    const LayerStack before = doc->layers();
    const int steps = doc->undoStack()->count();
    QString why;
    CHECK_FALSE(w.trimCanvas(&why));
    CHECK(why == QStringLiteral("the canvas is blank"));
    action(w, "trim")->trigger();
    CHECK(doc->undoStack()->count() == steps);
    CHECK(doc->layers() == before);
    CHECK(w.statusBar()->currentMessage() == QStringLiteral("Nothing to trim: the canvas is blank"));
}

TEST_CASE("Trim reads what the canvas shows: a hidden layer's cells don't count, and it works under Micron (#610)",
          "[trim]") {
    MainWindow w;
    paintMargins(w);
    Document* doc = w.document();
    // a mark in the top-left corner on a layer of its own, then hidden
    const LayerId corner = doc->addLayer(LayerKind::Cells);
    REQUIRE(corner);
    Cell mark;
    mark.ch = U'*';
    CellEdit e;
    e.changes.push_back({0, 0, doc->layerCanvas().at(0, 0), mark});
    REQUIRE(doc->edit(e));
    LayerProperties props = doc->layers().find(corner)->props;
    props.visible = false;
    REQUIRE(doc->setLayerProperties(corner, props, QStringLiteral("Hide")));
    REQUIRE(doc->setTarget(Target::Micron));
    QString why;
    REQUIRE(w.trimCanvas(&why));
    CHECK(doc->canvas().width() == 6);
    CHECK(doc->canvas().height() == 4);
}

TEST_CASE("a steps file's trim step gives what the menu gives (#610)", "[trim][replay]") {
    MainWindow w;
    paintMargins(w);
    Document* doc = w.document();
    const project::Project start = doc->project();
    w.canvasView()->setSelection(Selection(CellRect{4, 3, 2, 2}));
    QString why;
    REQUIRE(w.trimCanvas(&why));

    const steps::Script s = steps::parse(
        R"({"version": 1, "start": {"blank": [1, 1]}, "steps": [
            {"name": "box", "action": "select", "rect": [4, 3, 5, 4]},
            {"name": "trim", "action": "trim"}]})");
    Selection after;
    const auto out = bwcli::replay::run(s, start, [&](const bwcli::replay::Moment& m) {
        if (!m.before && m.step.name == "trim")
            after = m.selection;
    });
    REQUIRE(out.captures.size() == 2);
    CHECK(out.captures[1].project.layers == doc->layers());
    CHECK(after == w.canvasView()->selection());
    CHECK(blankEdgeRows(composite(out.captures[1].project.layers, {})) == 0);

    // run again on the trimmed canvas, it changes nothing and a note says so
    const steps::Script again = steps::parse(
        R"({"version": 1, "start": {"blank": [1, 1]}, "steps": [{"name": "again", "action": "trim"}]})");
    const auto twice = bwcli::replay::run(again, doc->project());
    REQUIRE(twice.captures.size() == 1);
    CHECK(twice.captures[0].project.layers == doc->layers());
    REQUIRE_FALSE(twice.notes.empty());
    CHECK(twice.notes.back().find("changes nothing: no edge is blank") != std::string::npos);
}

TEST_CASE("Zoom In and Zoom Out keep the cell cursor in the viewport (#723)") {
    MainWindow w;
    w.resize(900, 700);
    w.show();
    QString error;
    REQUIRE(w.newCanvas(QSize(160, 100), false, &error));
    CanvasView* view = w.canvasView();
    QScrollArea* scroll = w.canvasScroll();
    QApplication::processEvents();
    const auto cursorShown = [&] {
        const QRect r = view->cellRect(view->cellCursor());
        const QRect onScreen(view->mapTo(scroll->viewport(), r.topLeft()), r.size());
        return scroll->viewport()->rect().contains(onScreen);
    };
    action(w, "zoomReset")->trigger();
    view->setZoom(2);
    view->setCellCursor(Cursor{150, 90});
    const QRect r = view->cellRect(view->cellCursor());
    scroll->ensureVisible(r.center().x(), r.center().y(), r.width(), r.height());
    QApplication::processEvents();
    REQUIRE(cursorShown());

    for (int z = 3; z <= 5; ++z) {
        action(w, "zoomIn")->trigger();
        QApplication::processEvents();
        REQUIRE(view->zoom() == z);
        CHECK(cursorShown());
    }
    for (int z = 4; z >= 1; --z) {
        action(w, "zoomOut")->trigger();
        QApplication::processEvents();
        REQUIRE(view->zoom() == z);
        CHECK(cursorShown());
    }
}

namespace {
// A wheel event at `at` (view pixels) with `angle` units of vertical wheel.
QWheelEvent wheelAt(CanvasView* v, QPoint at, int angle, Qt::KeyboardModifiers mods, QPoint pixel = {}) {
    const QPointF global = v->mapToGlobal(QPointF(at));
    return QWheelEvent(QPointF(at), global, pixel, QPoint(0, angle), Qt::NoButton, mods, Qt::NoScrollPhase, false);
}

}  // namespace

TEST_CASE("Zoom: Ctrl+wheel keeps the cell under the pointer under it, a plain wheel scrolls") {
    MainWindow w;
    w.resize(900, 700);
    w.show();
    QString error;
    REQUIRE(w.newCanvas(QSize(160, 100), false, &error));
    CanvasView* view = w.canvasView();
    QScrollArea* scroll = w.canvasScroll();
    view->setZoom(2);
    QApplication::processEvents();
    scroll->horizontalScrollBar()->setValue(300);
    scroll->verticalScrollBar()->setValue(200);
    QApplication::processEvents();
    REQUIRE(scroll->horizontalScrollBar()->value() == 300);
    const QPoint pointer(220, 130);  // in the viewport
    const QPoint at = view->mapFrom(scroll->viewport(), pointer);
    const QPoint cell = view->cellAt(at);

    SECTION("zooming in and out") {
        for (int z : {3, 4, 5, 4, 3, 2}) {
            const int up = z > view->zoom() ? 120 : -120;
            // the pointer stays on the same viewport point; it is mapped again from there
            const QPoint now = view->mapFrom(scroll->viewport(), pointer);
            QWheelEvent e = wheelAt(view, now, up, Qt::ControlModifier);
            QApplication::sendEvent(view, &e);
            QApplication::processEvents();
            REQUIRE(view->zoom() == z);
            const QRect r = view->cellRect(cell);
            const QRect cellOnPort(view->mapTo(scroll->viewport(), r.topLeft()), r.size());
            CHECK(cellOnPort.contains(pointer));
        }
    }
    SECTION("a plain wheel does not zoom") {
        QWheelEvent e = wheelAt(view, at, 120, Qt::NoModifier);
        QApplication::sendEvent(view, &e);
        QApplication::processEvents();
        CHECK(view->zoom() == 2);
        // the view leaves it to the scroll area, which scrolls up
        CHECK_FALSE(e.isAccepted());
        QWheelEvent onPort(QPointF(pointer), scroll->viewport()->mapToGlobal(QPointF(pointer)), QPoint(), QPoint(0, 120),
                           Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(scroll->viewport(), &onPort);
        CHECK(view->zoom() == 2);
        CHECK(scroll->verticalScrollBar()->value() < 200);
    }
    SECTION("small deltas add up to one step per notch") {
        for (int i = 0; i < 3; ++i) {
            QWheelEvent e = wheelAt(view, at, 40, Qt::ControlModifier);
            QApplication::sendEvent(view, &e);
            CHECK(view->zoom() == (i < 2 ? 2 : 3));
        }
        // a notch the other way after a part of one goes back one step only
        QWheelEvent half = wheelAt(view, view->mapFrom(scroll->viewport(), pointer), -60, Qt::ControlModifier);
        QApplication::sendEvent(view, &half);
        CHECK(view->zoom() == 3);
        QWheelEvent rest = wheelAt(view, view->mapFrom(scroll->viewport(), pointer), -60, Qt::ControlModifier);
        QApplication::sendEvent(view, &rest);
        CHECK(view->zoom() == 2);
    }
    SECTION("pixel deltas alone also zoom") {
        QWheelEvent e(QPointF(at), view->mapToGlobal(QPointF(at)), QPoint(0, 40), QPoint(0, 0), Qt::NoButton,
                      Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view, &e);
        CHECK(view->zoom() == 3);
    }
}

TEST_CASE("Zoom: the cursor-into-view rule does not apply to the wheel") {
    MainWindow w;
    w.resize(900, 700);
    w.show();
    QString error;
    REQUIRE(w.newCanvas(QSize(160, 100), false, &error));
    CanvasView* view = w.canvasView();
    QScrollArea* scroll = w.canvasScroll();
    view->setZoom(2);
    view->setCellCursor(Cursor{20, 10});
    QApplication::processEvents();
    scroll->horizontalScrollBar()->setValue(0);
    scroll->verticalScrollBar()->setValue(0);
    const QRect r = view->cellRect(view->cellCursor());
    REQUIRE(scroll->viewport()->rect().contains(QRect(view->mapTo(scroll->viewport(), r.topLeft()), r.size())));
    // wheel-zoom far from the cursor, at the bottom right of the viewport
    const QPoint pointer = scroll->viewport()->rect().bottomRight() - QPoint(5, 5);
    for (int i = 0; i < 4; ++i) {
        QWheelEvent e = wheelAt(view, view->mapFrom(scroll->viewport(), pointer), 120, Qt::ControlModifier);
        QApplication::sendEvent(view, &e);
    }
    REQUIRE(view->zoom() == 6);
    const QRect now = view->cellRect(view->cellCursor());
    CHECK_FALSE(scroll->viewport()->rect().contains(QRect(view->mapTo(scroll->viewport(), now.topLeft()), now.size())));
}

TEST_CASE("Zoom: starts at 1 and the level is remembered") {
    {
        MainWindow w;
        CHECK(w.canvasView()->zoom() == 1);
        w.canvasView()->setZoom(5);
    }
    MainWindow again;
    CHECK(again.canvasView()->zoom() == 5);
    CHECK(again.canvasView()->size() == again.renderer().imageSize() * 5);
}

TEST_CASE("Zoom: Zoom In is off at 8 and Zoom Out at 1") {
    {
        MainWindow w;
        CanvasView* v = w.canvasView();
        CHECK(action(w, "zoomIn")->isEnabled());
        CHECK_FALSE(action(w, "zoomOut")->isEnabled());  // 1 at start
        v->setZoom(4);
        CHECK(action(w, "zoomIn")->isEnabled());
        CHECK(action(w, "zoomOut")->isEnabled());
        v->setZoom(8);
        CHECK_FALSE(action(w, "zoomIn")->isEnabled());
        CHECK(action(w, "zoomOut")->isEnabled());
        action(w, "zoomOut")->trigger();
        CHECK(action(w, "zoomIn")->isEnabled());
        action(w, "zoomReset")->trigger();
        CHECK_FALSE(action(w, "zoomOut")->isEnabled());
    }
    // a remembered 8 shows the same at start-up
    {
        MainWindow w;
        w.canvasView()->setZoom(8);
    }
    MainWindow w;
    CHECK(w.canvasView()->zoom() == 8);
    CHECK_FALSE(action(w, "zoomIn")->isEnabled());
    CHECK(action(w, "zoomOut")->isEnabled());
}

TEST_CASE("undo and redo of Canvas Size keep the cursor at the nearest cell, not 0,0") {
    MainWindow w;
    Document* doc = w.document();
    CanvasView* view = w.canvasView();
    runDialog(w, [](CanvasSizeDialog* d) {
        d->widthBox()->setValue(80);
        d->heightBox()->setValue(40);
    });
    REQUIRE(doc->canvas().width() == 80);
    REQUIRE(doc->canvas().height() == 40);
    view->setCellCursor(Cursor{70, 30});
    REQUIRE(view->cellCursor() == Cursor{70, 30});

    runDialog(w, [](CanvasSizeDialog* d) {
        d->widthBox()->setValue(40);
        d->heightBox()->setValue(20);
        d->setAnchor(Anchor::TopLeft);
    });
    REQUIRE(doc->canvas().width() == 40);
    CHECK(view->cellCursor() == Cursor{39, 19});

    doc->undoStack()->undo();
    CHECK(doc->canvas().width() == 80);
    CHECK(view->cellCursor() == Cursor{70, 30});

    doc->undoStack()->redo();
    CHECK(view->cellCursor() == Cursor{39, 19});
}

namespace {

// A 80x40 canvas with the cursor at (70, 30); a size step to 40x20 follows
// from `step`, and undo and redo must keep the cursor at the nearest cell.
// `back` is where the cursor should be after the step.
void cursorAcrossStep(MainWindow& w, const std::function<void()>& step, Cursor back) {
    Document* doc = w.document();
    CanvasView* view = w.canvasView();
    const int steps = doc->undoStack()->index();
    const Cursor far = view->cellCursor();
    step();
    REQUIRE(doc->undoStack()->index() == steps + 1);
    CHECK(view->cellCursor() == back);
    doc->undoStack()->undo();
    CHECK(view->cellCursor() == far);
    doc->undoStack()->redo();
    CHECK(view->cellCursor() == back);
    doc->undoStack()->undo();
    CHECK(view->cellCursor() == far);
}

void bigCanvas(MainWindow& w) {
    QString error;
    REQUIRE(w.newCanvas(QSize(80, 40), true, &error));
    // art in the lower right, so Trim leaves a box that excludes the origin
    Document* doc = w.document();
    CellEdit e;
    Cell c;
    c.ch = U'x';
    for (int y = 20; y < 36; ++y)
        for (int x = 50; x < 76; ++x)
            e.changes.push_back({x, y, doc->canvas().at(x, y), c});
    REQUIRE(doc->edit(e));
}

} // namespace

TEST_CASE("Crop to Selection and Trim, undone and redone, keep the cursor at the nearest cell (#729)",
          "[crop][trim][cursor]") {
    MainWindow w;
    bigCanvas(w);
    CanvasView* view = w.canvasView();

    // cursor outside the selection: it clamps into the new canvas, undo puts it back
    view->setSelection(Selection(CellRect{50, 20, 10, 5}));
    view->setCellCursor(Cursor{70, 30});
    cursorAcrossStep(w, [&] { action(w, "cropToSelection")->trigger(); }, Cursor{9, 4});
    CHECK(view->selection() == Selection(CellRect{50, 20, 10, 5}));

    // a cursor inside the selection moves with its cell
    view->setSelection(Selection(CellRect{50, 20, 10, 5}));
    view->setCellCursor(Cursor{52, 22});
    cursorAcrossStep(w, [&] { action(w, "cropToSelection")->trigger(); }, Cursor{2, 2});

    // Trim: art covers x 50..75, y 20..35 of 80x40; (2, 3) is in the blank margin
    for (Cursor at : {Cursor{70, 30}, Cursor{2, 3}, Cursor{79, 39}}) {
        view->setCellCursor(at);
        const Cursor expect{std::clamp(at.x - 50, 0, 25), std::clamp(at.y - 20, 0, 15)};
        cursorAcrossStep(w, [&] { action(w, "trim")->trigger(); }, expect);
    }
}

TEST_CASE("Canvas Size from any anchor, undone and redone, keeps the cursor at the nearest cell (#729)",
          "[cursor]") {
    for (Anchor a : {Anchor::TopRight, Anchor::Centre, Anchor::Bottom, Anchor::BottomLeft, Anchor::BottomRight}) {
        MainWindow w;
        bigCanvas(w);
        CanvasView* view = w.canvasView();
        view->setCellCursor(Cursor{70, 30});
        const CellShift s = anchorShift(80, 40, 40, 20, a);
        const Cursor expect{std::clamp(70 + s.dx, 0, 39), std::clamp(30 + s.dy, 0, 19)};
        cursorAcrossStep(w,
                         [&] {
                             runDialog(w, [a](CanvasSizeDialog* d) {
                                 d->widthBox()->setValue(40);
                                 d->heightBox()->setValue(20);
                                 d->setAnchor(a);
                             });
                         },
                         expect);
    }
}

TEST_CASE("undo across several Canvas Size steps in a row keeps the cursor at the nearest cell (#729)",
          "[cursor]") {
    MainWindow w;
    bigCanvas(w);
    Document* doc = w.document();
    CanvasView* view = w.canvasView();
    view->setCellCursor(Cursor{70, 30});
    const std::vector<std::pair<int, int>> sizes{{60, 30}, {30, 15}, {90, 50}, {10, 5}};
    std::vector<Cursor> seen{view->cellCursor()};
    for (auto [wd, ht] : sizes) {
        runDialog(w, [&](CanvasSizeDialog* d) {
            d->widthBox()->setValue(wd);
            d->heightBox()->setValue(ht);
            d->setAnchor(Anchor::TopLeft);
        });
        REQUIRE(doc->canvas().width() == wd);
        seen.push_back(view->cellCursor());
    }
    CHECK(seen.back() == Cursor{9, 4});
    for (std::size_t i = sizes.size(); i-- > 0;) {
        doc->undoStack()->undo();
        CHECK(view->cellCursor() == seen[i]);
    }
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        doc->undoStack()->redo();
        CHECK(view->cellCursor() == seen[i + 1]);
    }
}

TEST_CASE("undo of a Canvas Size step keeps the cursor when the active layer is a reference or generator (#729)",
          "[cursor]") {
    for (LayerKind kind : {LayerKind::Reference, LayerKind::Generator}) {
        MainWindow w;
        project::Project p;
        p.layers = LayerStack(80, 40);
        p.layers.add(makeLayer(LayerKind::Cells, 80, 40));
        const LayerId top = p.layers.add(makeLayer(kind, 80, 40));
        Document* doc = w.document();
        doc->replace(p, QStringLiteral("cursor.bwp"), FileForm::ProjectZip);
        REQUIRE(doc->setActiveLayer(top));
        w.canvasView()->setCellCursor(Cursor{70, 30});
        REQUIRE(w.canvasView()->cellCursor() == Cursor{70, 30});
        cursorAcrossStep(w,
                         [&] {
                             runDialog(w, [](CanvasSizeDialog* d) {
                                 d->widthBox()->setValue(40);
                                 d->heightBox()->setValue(20);
                             });
                         },
                         Cursor{39, 19});
    }
}

TEST_CASE("Zoom: Ctrl+wheel beside a canvas smaller than the viewport zooms too (review #743)") {
    MainWindow w;
    w.resize(1400, 900);
    w.show();
    QString error;
    REQUIRE(w.newCanvas(QSize(40, 12), false, &error));
    CanvasView* view = w.canvasView();
    QScrollArea* scroll = w.canvasScroll();
    view->setZoom(1);
    QApplication::processEvents();
    QWidget* port = scroll->viewport();
    // the left margin beside the centred canvas, as Qt delivers it: to the
    // widget under the pointer, which is the viewport, not the view
    const QPoint pointer(5, port->height() / 2);
    REQUIRE(view->width() < port->width() - 20);
    REQUIRE(port->childAt(pointer) == nullptr);
    QWheelEvent e(QPointF(pointer), port->mapToGlobal(QPointF(pointer)), QPoint(), QPoint(0, 120), Qt::NoButton,
                  Qt::ControlModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(port, &e);
    QApplication::processEvents();
    CHECK(view->zoom() == 2);
}

TEST_CASE("Zoom: Ctrl+wheel beside a tall narrow canvas zooms, it doesn't page the view (review #743)") {
    MainWindow w;
    w.resize(1400, 900);
    w.show();
    QString error;
    REQUIRE(w.newCanvas(QSize(40, 200), false, &error));
    CanvasView* view = w.canvasView();
    QScrollArea* scroll = w.canvasScroll();
    view->setZoom(1);
    QApplication::processEvents();
    QWidget* port = scroll->viewport();
    scroll->verticalScrollBar()->setValue(800);
    const QPoint pointer(5, port->height() / 2);
    REQUIRE(port->childAt(pointer) == nullptr);
    QWheelEvent e(QPointF(pointer), port->mapToGlobal(QPointF(pointer)), QPoint(), QPoint(0, 120), Qt::NoButton,
                  Qt::ControlModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(port, &e);
    QApplication::processEvents();
    CHECK(view->zoom() == 2);
    INFO("vertical scroll after the Ctrl+wheel: " << scroll->verticalScrollBar()->value());
    CHECK(scroll->verticalScrollBar()->value() >= 800);
}

TEST_CASE("Zoom: a sideways Ctrl+wheel over the margin is swallowed, and a stale partial notch is forgotten (review #743)") {
    MainWindow w;
    w.resize(1400, 900);
    w.show();
    QString error;
    REQUIRE(w.newCanvas(QSize(40, 200), false, &error));
    CanvasView* view = w.canvasView();
    QScrollArea* scroll = w.canvasScroll();
    view->setZoom(1);
    QApplication::processEvents();
    QWidget* port = scroll->viewport();
    scroll->horizontalScrollBar()->setValue(0);
    scroll->verticalScrollBar()->setValue(800);
    const QPoint pointer(5, port->height() / 2);
    auto wheel = [&](QPoint angle) {
        QWheelEvent e(QPointF(pointer), port->mapToGlobal(QPointF(pointer)), QPoint(), angle, Qt::NoButton,
                      Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(port, &e);
        return e.isAccepted();
    };
    CHECK(wheel(QPoint(120, 0)));
    CHECK(view->zoom() == 1);
    CHECK(scroll->verticalScrollBar()->value() == 800);
    // 100 units is no step; after a pause the next 100 doesn't add to it
    CHECK(wheel(QPoint(0, 100)));
    CHECK(view->zoom() == 1);
    QThread::msleep(600);
    CHECK(wheel(QPoint(0, 100)));
    CHECK(view->zoom() == 1);
    // but two in quick succession do
    CHECK(wheel(QPoint(0, 100)));
    CHECK(view->zoom() == 2);
}
