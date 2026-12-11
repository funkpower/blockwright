// The ramp gradient tool in the main window (PLAN §10, issues #92, #160): in
// the Tools menu and the toolbox with its key, its settings in Tool Options
// and kept between runs, and linear, radial and dithered drags through the
// window system,
// previewed as they go and landing as one undo step inside the selection and
// the alpha lock, ladder-lint clean.

#include "canvas_view.h"
#include "document.h"
#include "draw_tools.h"
#include "lint_dock.h"
#include "main_window.h"
#include "tool.h"
#include "tool_options.h"
#include "toolbox.h"

#include "scratch_settings.h"
#include "system_input.h"

#include "blockwright/ansi.h"
#include "blockwright/brushes/gradient.h"
#include "blockwright/brushes/guard.h"
#include "blockwright/layer.h"
#include "blockwright/lint.h"
#include "blockwright/ramp.h"
#include "blockwright/selection.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QToolButton>
#include "undo_stack.h"

#include <algorithm>
#include <utility>
#include <vector>

using namespace bw;

namespace {

constexpr int kW = 40, kH = 10;

QAction* act(MainWindow& w, const QString& name) {
    auto* a = w.findChild<QAction*>(name);
    REQUIRE(a);
    return a;
}

GradientTool* useGradient(MainWindow& w) {
    act(w, QStringLiteral("gradientTool"))->trigger();
    REQUIRE(w.tools()->active()->id() == QStringLiteral("gradient"));
    auto* t = qobject_cast<GradientTool*>(w.tools()->active());
    REQUIRE(t);
    return t;
}

// The gradient's settings, forgotten before and after a test, from the
// scratch settings only.
struct FreshGradientSettings {
    static QString dir() { return QFileInfo(bwtest::scratchSettingsFile()).absolutePath(); }
    static void clear() {
        REQUIRE(bwtest::settingsInScratch(dir()));
        appSettings()->remove(QStringLiteral("gradient"));
    }
    FreshGradientSettings() { clear(); }
    ~FreshGradientSettings() {
        if (bwtest::settingsInScratch(dir()))
            appSettings()->remove(QStringLiteral("gradient"));
    }
};

// A blank kW × kH document in a shown window, so a drag reaches every
// column.
void blank(MainWindow& w) {
    if (!w.isVisible())
        REQUIRE(bwtest::showExposed(&w));
    AnsiDocument doc;
    doc.canvas = Canvas(kW, kH);
    w.document()->replace(std::move(doc), QString());
    REQUIRE(w.document()->canvas().width() == kW);
}

QPointF centre(CanvasView* v, QPoint cell) { return QRectF(v->cellRect(cell)).center(); }

// A press at `from` and moves a cell at a time along the row, then down the
// column, to `to`, through the window system; released there unless `hold`.
void drag(CanvasView* v, QPoint from, QPoint to, Qt::MouseButton button = Qt::LeftButton, bool hold = false) {
    bwtest::systemMouse(v, QEvent::MouseButtonPress, centre(v, from), button, button);
    QPoint at = from;
    while (at != to) {
        if (at.x() != to.x())
            at.rx() += to.x() > at.x() ? 1 : -1;
        else
            at.ry() += to.y() > at.y() ? 1 : -1;
        bwtest::systemMouse(v, QEvent::MouseMove, centre(v, at), Qt::NoButton, button);
    }
    if (!hold)
        bwtest::systemMouse(v, QEvent::MouseButtonRelease, centre(v, to), button, Qt::NoButton);
}

void release(CanvasView* v, QPoint at, Qt::MouseButton button = Qt::LeftButton) {
    bwtest::systemMouse(v, QEvent::MouseButtonRelease, centre(v, at), button, Qt::NoButton);
}

// The rungs the core gives every cell of the canvas for this drag.
std::vector<int> expected(const Ramp& ramp, GradientShape shape, QPoint from, QPoint to, int fromRung, int toRung) {
    Gradient g;
    g.shape = shape;
    g.x0 = from.x(), g.y0 = from.y(), g.x1 = to.x(), g.y1 = to.y();
    g.fromRung = fromRung, g.toRung = toRung;
    return gradientRungs(ramp, g, kW, kH);
}

int rungAt(MainWindow& w, int x, int y) {
    const auto r = rungOf(w.canvasView()->ramp(), w.document()->canvas().at(x, y));
    REQUIRE(r);
    return *r;
}

Canvas applied(Canvas c, const CellEdit& e) {
    e.apply(c);
    return c;
}

bool sameCells(const Canvas& a, const Canvas& b) {
    if (a.width() != b.width() || a.height() != b.height())
        return false;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x)
            if (!(a.at(x, y) == b.at(x, y)))
                return false;
    return true;
}

} // namespace

TEST_CASE("the ramp gradient is in the Tools menu and with fill in the toolbox, on Ctrl+Shift+G", "[gradient]") {
    FreshGradientSettings fresh;
    MainWindow w;
    QAction* a = act(w, QStringLiteral("gradientTool"));
    CHECK(a->shortcut() == QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G));
    CHECK(a->toolTip().contains(a->shortcut().toString(QKeySequence::NativeText)));
    // in the fill tool's group
    QToolButton* b = w.toolbox()->buttonFor(QStringLiteral("gradient"));
    REQUIRE(b);
    CHECK(b == w.toolbox()->buttonFor(QStringLiteral("fill")));
    REQUIRE(b->menu());
    CHECK(b->menu()->actions().contains(a));
    useGradient(w);
    CHECK(a->isChecked());
    // the group's button takes it
    CHECK(b->defaultAction() == a);
}

TEST_CASE("a linear gradient drag fills the canvas along the ramp as the core does, one undo step", "[gradient]") {
    FreshGradientSettings fresh;
    MainWindow w;
    blank(w);
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    const Ramp ramp = v->ramp();
    REQUIRE(ramp.name == "steel");
    const int top = ramp.topRung();
    CHECK(t->shape() == GradientShape::Linear);
    CHECK(t->fromRung() == 0);
    CHECK(t->toRung() >= top);  // the whole ramp

    const QPoint from(2, 4), to(37, 4);
    drag(v, from, to);
    const std::vector<int> want = expected(ramp, GradientShape::Linear, from, to, 0, top);
    REQUIRE(want.size() == size_t(kW * kH));
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            INFO(x << "," << y);
            CHECK(rungAt(w, x, y) == want[size_t(y * kW + x)]);
        }
    // dark at the press, light at the release, never back down along the
    // drag, the same down every column
    CHECK(rungAt(w, from.x(), 0) == 0);
    CHECK(rungAt(w, to.x(), 9) == top);
    for (int x = 1; x < kW; ++x)
        CHECK(rungAt(w, x - 1, 0) <= rungAt(w, x, 0));
    for (int y = 1; y < kH; ++y)
        for (int x = 0; x < kW; ++x)
            CHECK(rungAt(w, x, y) == rungAt(w, x, 0));
    // every rung of the ladder is there
    for (int r = 0; r <= top; ++r) {
        INFO("rung " << r);
        bool found = false;
        for (int x = 0; x < kW; ++x)
            found = found || rungAt(w, x, 0) == r;
        CHECK(found);
    }

    CHECK(w.document()->undoStack()->count() == 1);
    w.document()->undoStack()->undo();
    CHECK(sameCells(w.document()->canvas(), Canvas(kW, kH)));
}

namespace {

std::vector<std::pair<int, int>> dithered(const Canvas& c) {
    std::vector<std::pair<int, int>> at;
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x)
            if (c.at(x, y).dithered)
                at.emplace_back(x, y);
    return at;
}

bool identicalCells(const Canvas& a, const Canvas& b) {
    if (a.width() != b.width() || a.height() != b.height())
        return false;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x)
            if (!identical(a.at(x, y), b.at(x, y)))
                return false;
    return true;
}

size_t specks(const lint::LintReport& r) {
    return size_t(std::count_if(r.findings.begin(), r.findings.end(), [](const lint::Finding& f) {
        return f.kind == lint::Finding::Kind::Speckle;
    }));
}

} // namespace

TEST_CASE("a Bayer gradient drag lands the core's dither with its marks, through undo and redo, and the lint sees no speck in it",
          "[gradient][lint]") {
    FreshGradientSettings fresh;
    MainWindow w;
    blank(w);
    CanvasView* v = w.canvasView();
    Document* doc = w.document();
    GradientTool* t = useGradient(w);
    t->setBanding(GradientBanding::Bayer);
    const Ramp ramp = v->ramp();
    const QPoint from(2, 4), to(37, 4);
    drag(v, from, to);

    Gradient g;
    g.banding = GradientBanding::Bayer;
    g.toRung = ramp.topRung();
    g.x0 = from.x(), g.y0 = from.y(), g.x1 = to.x(), g.y1 = to.y();
    StrokeOptions options;
    options.ice = doc->ansi().ice;
    const Canvas want = applied(Canvas(kW, kH), rampGradient(Canvas(kW, kH), ramp, g, options));
    CHECK(identicalCells(doc->canvas(), want));
    const std::vector<std::pair<int, int>> marks = dithered(doc->canvas());
    REQUIRE(marks.size() > 20);
    CHECK(dithered(doc->layerCanvas()) == marks);

    // the Lint dock's lint finds no speck; read without the marks, the
    // same cells are specks
    const lint::LintReport report = dockLint(doc->canvas(), doc->ansi().ice);
    CHECK(specks(report) == 0);
    Canvas unmarked = doc->canvas();
    for (const auto& [x, y] : marks)
        unmarked.at(x, y).dithered = false;
    CHECK(specks(dockLint(unmarked, doc->ansi().ice)) > 0);

    // one undo step: undo takes the dither and its marks, redo brings both
    REQUIRE(doc->undoStack()->count() == 1);
    doc->undoStack()->undo();
    CHECK(identicalCells(doc->canvas(), Canvas(kW, kH)));
    CHECK(dithered(doc->layerCanvas()).empty());
    doc->undoStack()->redo();
    CHECK(identicalCells(doc->canvas(), want));
    CHECK(dithered(doc->layerCanvas()) == marks);

    // a cell drawn over a dithered one: a new look drops its mark, the same
    // look keeps it
    const auto [mx, my] = marks.front();
    const Cell was = doc->layerCanvas().at(mx, my);
    Cell same = was;
    same.dithered = false;
    REQUIRE(doc->edit(CellEdit{{CellChange{mx, my, was, rungCell(ramp, *rungOf(ramp, was) - 1)}}}));
    CHECK_FALSE(doc->layerCanvas().at(mx, my).dithered);
    doc->undoStack()->undo();
    CHECK(doc->layerCanvas().at(mx, my).dithered);
    CHECK_FALSE(doc->edit(CellEdit{{CellChange{mx, my, was, same}}}));  // nothing to do
    CHECK(doc->layerCanvas().at(mx, my).dithered);
}

TEST_CASE("a radial gradient drag rings out from the press", "[gradient]") {
    FreshGradientSettings fresh;
    MainWindow w;
    blank(w);
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    auto* dock = w.findChild<ToolOptions*>();
    REQUIRE(dock);
    dock->gradientShapeBox()->setCurrentIndex(dock->gradientShapeBox()->findData(int(GradientShape::Radial)));
    REQUIRE(t->shape() == GradientShape::Radial);
    const Ramp ramp = v->ramp();
    const int top = ramp.topRung();

    const QPoint from(20, 5), to(34, 5);
    drag(v, from, to);
    const std::vector<int> want = expected(ramp, GradientShape::Radial, from, to, 0, top);
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            INFO(x << "," << y);
            CHECK(rungAt(w, x, y) == want[size_t(y * kW + x)]);
        }
    // darkest at the centre, lighter outward, the same either side
    CHECK(rungAt(w, from.x(), from.y()) == 0);
    for (int d = 1; d < 19; ++d) {
        INFO("d " << d);
        CHECK(rungAt(w, from.x() - d, from.y()) == rungAt(w, from.x() + d, from.y()));
        CHECK(rungAt(w, from.x() + d - 1, from.y()) <= rungAt(w, from.x() + d, from.y()));
    }
    CHECK(rungAt(w, 0, 0) > rungAt(w, from.x() + 2, from.y()));
    CHECK(w.document()->undoStack()->count() == 1);
}

TEST_CASE("the gradient's right button runs the rungs the other way", "[gradient]") {
    FreshGradientSettings fresh;
    MainWindow w;
    blank(w);
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    t->setRungs(2, 9);
    const QPoint from(2, 4), to(37, 4);
    drag(v, from, to, Qt::RightButton);
    const std::vector<int> want = expected(v->ramp(), GradientShape::Linear, from, to, 9, 2);
    for (int x = 0; x < kW; ++x)
        CHECK(rungAt(w, x, 0) == want[size_t(x)]);
    CHECK(rungAt(w, from.x(), 0) == 9);
    CHECK(rungAt(w, to.x(), 0) == 2);
    CHECK(w.document()->undoStack()->count() == 1);
}

TEST_CASE("the gradient's preview is the edit that lands, and nothing lands before release", "[gradient]") {
    FreshGradientSettings fresh;
    MainWindow w;
    blank(w);
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    const Canvas before = w.document()->canvas();

    const QPoint from(5, 1), to(30, 8);
    drag(v, from, to, Qt::LeftButton, /*hold=*/true);
    REQUIRE(t->dragging());
    const CellEdit shown = t->pending();
    REQUIRE_FALSE(shown.empty());
    // the preview isn't an edit
    CHECK(sameCells(w.document()->canvas(), before));
    CHECK(w.document()->undoStack()->count() == 0);
    // the document previews the same cells
    const CellEdit previewed = w.document()->previewEdit(shown);
    CHECK(previewed.changes.size() == shown.changes.size());

    release(v, to);
    CHECK_FALSE(t->dragging());
    CHECK(t->pending().empty());
    CHECK(sameCells(w.document()->canvas(), applied(before, shown)));
    CHECK(w.document()->undoStack()->count() == 1);
}

TEST_CASE("Esc drops a gradient drag; a change of shape or ramp mid-drag redoes it", "[gradient]") {
    FreshGradientSettings fresh;
    MainWindow w;
    blank(w);
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    auto* dock = w.findChild<ToolOptions*>();
    REQUIRE(dock);

    const QPoint from(20, 5), to(30, 5);
    drag(v, from, to, Qt::LeftButton, /*hold=*/true);
    const CellEdit linear = t->pending();
    dock->gradientShapeBox()->setCurrentIndex(dock->gradientShapeBox()->findData(int(GradientShape::Radial)));
    REQUIRE(t->dragging());
    const CellEdit radial = t->pending();
    CHECK(sameCells(applied(Canvas(kW, kH), radial),
                    [&] {
                        Canvas c(kW, kH);
                        const auto want = expected(v->ramp(), GradientShape::Radial, from, to, 0, t->toRung());
                        for (int y = 0; y < kH; ++y)
                            for (int x = 0; x < kW; ++x)
                                c.at(x, y) = rungCell(v->ramp(), want[size_t(y * kW + x)]);
                        return c;
                    }()));
    CHECK_FALSE(sameCells(applied(Canvas(kW, kH), linear), applied(Canvas(kW, kH), radial)));
    // a new ramp redoes it on that ramp
    v->setRamp(*findRamp("fire"));
    REQUIRE(t->dragging());
    for (const CellChange& c : t->pending().changes)
        CHECK(rungOf(*findRamp("fire"), c.after));

    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    CHECK(t->keyPress(&esc));
    CHECK_FALSE(t->dragging());
    release(v, to);
    CHECK(sameCells(w.document()->canvas(), Canvas(kW, kH)));
    CHECK(w.document()->undoStack()->count() == 0);
}

TEST_CASE("the gradient paints only inside the selection", "[gradient]") {
    FreshGradientSettings fresh;
    MainWindow w;
    blank(w);
    CanvasView* v = w.canvasView();
    useGradient(w);
    const CellRect box{8, 2, 20, 5};
    v->setSelection(Selection(box));
    drag(v, QPoint(8, 4), QPoint(27, 4));
    const Canvas& c = w.document()->canvas();
    int painted = 0;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const bool in = box.contains(x, y);
            INFO(x << "," << y);
            if (!in)
                CHECK(c.at(x, y) == Cell{});
            else
                painted += !(c.at(x, y) == Cell{});
        }
    CHECK(painted > box.width * box.height / 2);
    // the climb runs across the box
    CHECK(rungAt(w, box.x, 3) < rungAt(w, box.x + box.width - 1, 3));
    CHECK(w.document()->undoStack()->count() == 1);
}

TEST_CASE("the gradient leaves a locked layer's transparent cells alone", "[gradient][layers]") {
    FreshGradientSettings fresh;
    MainWindow w;
    blank(w);
    Document* doc = w.document();
    CanvasView* v = w.canvasView();
    act(w, QStringLiteral("newCellsLayer"))->trigger();
    REQUIRE(doc->active()->cells.at(0, 0).transparent);
    GradientTool* t = useGradient(w);
    // paint a box of the new layer opaque, unlocked
    const CellRect box{10, 3, 12, 4};
    v->setSelection(Selection(box));
    drag(v, QPoint(10, 4), QPoint(21, 4));
    v->setSelection(Selection());
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x)
            REQUIRE(doc->active()->cells.at(x, y).transparent == !box.contains(x, y));
    const Canvas opaque = doc->active()->cells;

    REQUIRE(doc->setLayerAlphaLocked(doc->activeLayer(), true));
    t->setRungs(1, 7);
    drag(v, QPoint(0, 4), QPoint(39, 4), Qt::RightButton);
    REQUIRE(doc->undoStack()->count() >= 2);
    int changed = 0;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            INFO(x << "," << y);
            const Cell& c = doc->active()->cells.at(x, y);
            CHECK(c.transparent == !box.contains(x, y));
            changed += box.contains(x, y) && !(c == opaque.at(x, y));
        }
    CHECK(changed > 0);
}

TEST_CASE("the gradient refuses a Pixels layer and says why in the status bar", "[gradient][layers]") {
    FreshGradientSettings fresh;
    MainWindow w;
    blank(w);
    Document* doc = w.document();
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    auto* label = w.findChild<QLabel*>(QStringLiteral("toolStatusLabel"));
    REQUIRE(label);
    REQUIRE_FALSE(label->text().contains(QStringLiteral("Pixels layer")));
    const LayerId cells = doc->activeLayer();
    // made active with the gradient already chosen: the status follows
    // (CanvasView::brushChanged on a change of active layer)
    act(w, QStringLiteral("newPixelLayer"))->trigger();
    REQUIRE(doc->active()->props.kind == LayerKind::Pixels);
    CHECK(label->isVisibleTo(&w));
    CHECK(label->text().contains(QStringLiteral("Pixels layer")));
    CHECK(t->status() == label->text());
    const Canvas layer = doc->active()->cells, shown = doc->canvas();
    const int undo = doc->undoStack()->count();

    // the whole ramp, shades and all, and a fill of whole colours only
    // (every rung a full block, which a pixel layer could hold)
    for (const auto& [from, to] : {std::pair{0, 99}, std::pair{kRungsPerStep, kRungsPerStep}}) {
        INFO("rungs " << from << " to " << to);
        t->setRungs(from, to);
        drag(v, QPoint(2, 4), QPoint(37, 4), Qt::LeftButton, /*hold=*/true);
        CHECK_FALSE(t->dragging());
        CHECK(t->pending().empty());
        release(v, QPoint(37, 4));
        CHECK(sameCells(doc->active()->cells, layer));
        CHECK(sameCells(doc->canvas(), shown));
        CHECK(doc->undoStack()->count() == undo);
        CHECK(label->text().contains(QStringLiteral("Pixels layer")));
    }

    // back on the cells layer the tool paints, and the status says so
    REQUIRE(doc->setActiveLayer(cells));
    CHECK_FALSE(label->text().contains(QStringLiteral("Pixels layer")));
    drag(v, QPoint(2, 4), QPoint(37, 4));
    CHECK(doc->undoStack()->count() == undo + 1);
}

TEST_CASE("the gradient paints a Text layer as it does a cells layer", "[gradient][layers]") {
    FreshGradientSettings fresh;
    MainWindow w;
    blank(w);
    Document* doc = w.document();
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    doc->addLayer(LayerKind::Text);
    REQUIRE(doc->active()->props.kind == LayerKind::Text);
    CHECK_FALSE(t->status().contains(QStringLiteral("Pixels layer")));
    const Canvas before = doc->active()->cells;
    const int undo = doc->undoStack()->count();

    const QPoint from(2, 4), to(37, 4);
    drag(v, from, to);
    Gradient g;
    g.x0 = from.x(), g.y0 = from.y(), g.x1 = to.x(), g.y1 = to.y();
    g.fromRung = t->fromRung(), g.toRung = t->toRung();
    const CellEdit want = rampGradient(before, v->ramp(), g, layerStrokeOptions(*doc->active()));
    REQUIRE_FALSE(want.empty());
    CHECK(sameCells(doc->active()->cells, applied(before, want)));
    CHECK(doc->undoStack()->count() == undo + 1);
}

TEST_CASE("a gradient drag is ladder-lint clean, and the tool says what a slanted fill adds", "[gradient][lint]") {
    FreshGradientSettings fresh;
    MainWindow w;
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    auto* dock = w.findChild<ToolOptions*>();
    REQUIRE(dock);
    for (const char* name : {"steel", "fire", "sunset"}) {
        v->setRamp(*findRamp(name));
        const Ramp ramp = v->ramp();
        REQUIRE(ramp.name == name);
        for (const GradientShape shape : {GradientShape::Linear, GradientShape::Radial}) {
            dock->gradientShapeBox()->setCurrentIndex(dock->gradientShapeBox()->findData(int(shape)));
            for (const auto& [from, to] : {std::pair{QPoint(2, 3), QPoint(36, 3)}, std::pair{QPoint(19, 5), QPoint(19, 9)},
                                           std::pair{QPoint(4, 1), QPoint(33, 8)}}) {
                blank(w);
                INFO(name << (shape == GradientShape::Radial ? " radial " : " linear ") << from.x() << ","
                          << from.y() << " to " << to.x() << "," << to.y());
                drag(v, from, to, Qt::LeftButton, /*hold=*/true);
                CHECK(t->added().empty());
                CHECK_FALSE(t->status().contains(QStringLiteral("lint")));
                release(v, to);
                const lint::LadderReport r = lint::checkLadder(w.document()->canvas(), ramp);
                for (const auto& f : r.findings)
                    UNSCOPED_INFO(f.message);
                CHECK(r.clean());
            }
        }
    }

    // In a selection on a field of one rung, a slanted fill can join a band
    // to the climb in an L (rampGradient's documented limit): the tool
    // reports it while dragging, as the lint finds it on release.
    dock->gradientShapeBox()->setCurrentIndex(dock->gradientShapeBox()->findData(int(GradientShape::Linear)));
    v->setRamp(*findRamp("steel"));
    const Ramp steel = v->ramp();
    bool reported = false;
    for (int dy = 1; dy < 6 && !reported; ++dy)
        for (int x1 = 20; x1 < 36 && !reported; ++x1) {
            AnsiDocument field;
            field.canvas = Canvas(kW, kH);
            for (int y = 0; y < kH; ++y)
                for (int x = 0; x < kW; ++x)
                    field.canvas.at(x, y) = rungCell(steel, kRungsPerStep);
            w.document()->replace(std::move(field), QString());
            v->setSelection(Selection(CellRect{3, 1, 34, 8}));
            const Canvas start = w.document()->canvas();
            const QPoint from(4, 2), to(x1, 2 + dy);
            drag(v, from, to, Qt::LeftButton, /*hold=*/true);
            const std::vector<lint::LadderFinding> added = t->added();
            const QString status = t->status();
            release(v, to);
            if (added.empty())
                continue;
            reported = true;
            INFO("to " << x1 << "," << 2 + dy);
            CHECK(status.contains(QStringLiteral("adds %1 lint finding").arg(added.size())));
            std::vector<std::pair<int, int>> changed;
            const Canvas& after = w.document()->canvas();
            for (int y = 0; y < kH; ++y)
                for (int x = 0; x < kW; ++x)
                    if (!(after.at(x, y) == start.at(x, y)))
                        changed.push_back({x, y});
            CHECK(StrokeLint(start, steel).judge(after, changed) == added);
            for (const auto& f : added)
                CHECK(f.kind == lint::LadderFinding::Kind::WideRung);
        }
    CHECK(reported);
    // and forgets it once the drag is over
    CHECK(t->added().empty());
}

TEST_CASE("mirror mode adds nothing to a gradient, and Tool Options doesn't offer it", "[gradient]") {
    FreshGradientSettings fresh;
    const auto run = [](bool mirror, SymmetryMode mode) {
        MainWindow w;
        blank(w);
        CanvasView* v = w.canvasView();
        v->setSymmetry(Symmetry{mode});
        v->setMirror(mirror);
        useGradient(w);
        v->setSelection(Selection(CellRect{0, 0, 15, kH}));
        drag(v, QPoint(1, 2), QPoint(13, 7));
        return w.document()->canvas();
    };
    const Canvas plain = run(false, SymmetryMode::MirrorX);
    CHECK_FALSE(sameCells(plain, Canvas(kW, kH)));
    for (const SymmetryMode mode : {SymmetryMode::MirrorX, SymmetryMode::MirrorY, SymmetryMode::MirrorXY,
                                    SymmetryMode::Radial}) {
        INFO(int(mode));
        CHECK(sameCells(run(true, mode), plain));
    }
    MainWindow w;
    useGradient(w);
    auto* dock = w.findChild<ToolOptions*>();
    REQUIRE(dock);
    CHECK_FALSE(dock->shown().testFlag(ToolOptions::Option::Symmetry));
}

TEST_CASE("Tool Options shows the gradient's shape, rungs on the ramp and banding", "[gradient]") {
    FreshGradientSettings fresh;
    MainWindow w;
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    auto* dock = w.findChild<ToolOptions*>();
    REQUIRE(dock);
    const ToolOptions::Options shown = dock->shown();
    CHECK(shown == (ToolOptions::Option::AlphaLock | ToolOptions::Option::Ramp | ToolOptions::Option::Gradient));
    for (QWidget* c : {static_cast<QWidget*>(dock->gradientShapeBox()), static_cast<QWidget*>(dock->gradientFromBox()),
                       static_cast<QWidget*>(dock->gradientToBox()), static_cast<QWidget*>(dock->gradientBandingBox()),
                       static_cast<QWidget*>(dock->rampBox()), static_cast<QWidget*>(dock->alphaLockBox())}) {
        INFO(c->objectName().toStdString());
        CHECK_FALSE(c->isHidden());
        CHECK_FALSE(c->toolTip().isEmpty());
    }
    CHECK(dock->sizeBox()->isHidden());
    CHECK(dock->symmetryBox()->isHidden());

    // the rungs run 0 to the ramp's top; a rung past a short ramp's top
    // shows as the top and comes back on a longer ramp
    v->setRamp(*findRamp("sunset"));
    CHECK(dock->gradientToBox()->maximum() == findRamp("sunset")->topRung());
    t->setRungs(1, 20);
    CHECK(dock->gradientToBox()->value() == 20);
    v->setRamp(*findRamp("grass"));
    CHECK(dock->gradientToBox()->maximum() == findRamp("grass")->topRung());
    CHECK(dock->gradientToBox()->value() == findRamp("grass")->topRung());
    CHECK(t->toRung() == 20);
    CHECK(t->status() == QStringLiteral("Ramp grass, linear, rung 1 to 12"));
    v->setRamp(*findRamp("sunset"));
    CHECK(dock->gradientToBox()->value() == 20);

    // the dock sets the tool
    dock->gradientFromBox()->setValue(3);
    dock->gradientToBox()->setValue(11);
    CHECK(t->fromRung() == 3);
    CHECK(t->toRung() == 11);
    dock->gradientShapeBox()->setCurrentIndex(dock->gradientShapeBox()->findData(int(GradientShape::Radial)));
    CHECK(t->shape() == GradientShape::Radial);
    // and follows it
    t->setShape(GradientShape::Linear);
    t->setRungs(6, 2);
    CHECK(dock->gradientShapeBox()->currentData().toInt() == int(GradientShape::Linear));
    CHECK(dock->gradientFromBox()->value() == 6);
    CHECK(dock->gradientToBox()->value() == 2);

    // cell-banded or the 4×4 Bayer, both on offer; the dock sets the tool
    // and follows it
    QComboBox* banding = dock->gradientBandingBox();
    REQUIRE(banding->count() == 2);
    CHECK(banding->currentData().toInt() == int(GradientBanding::Cells));
    auto* model = qobject_cast<QStandardItemModel*>(banding->model());
    REQUIRE(model);
    CHECK(model->item(0)->isEnabled());
    CHECK(model->item(1)->isEnabled());
    CHECK_FALSE(banding->itemData(1, Qt::ToolTipRole).toString().isEmpty());
    banding->setCurrentIndex(banding->findData(int(GradientBanding::Bayer)));
    CHECK(t->banding() == GradientBanding::Bayer);
    CHECK(t->status() == QStringLiteral("Ramp sunset, linear, Bayer, rung 6 to 2"));
    t->setBanding(GradientBanding::Cells);
    CHECK(banding->currentData().toInt() == int(GradientBanding::Cells));
    CHECK(t->status() == QStringLiteral("Ramp sunset, linear, rung 6 to 2"));
}

TEST_CASE("the gradient's shape and rungs are kept between runs", "[gradient][settings]") {
    FreshGradientSettings fresh;
    {
        MainWindow w;
        useGradient(w);
        auto* dock = w.findChild<ToolOptions*>();
        REQUIRE(dock);
        dock->gradientShapeBox()->setCurrentIndex(dock->gradientShapeBox()->findData(int(GradientShape::Radial)));
        dock->gradientFromBox()->setValue(2);
        dock->gradientToBox()->setValue(9);
        dock->gradientBandingBox()->setCurrentIndex(
            dock->gradientBandingBox()->findData(int(GradientBanding::Bayer)));
    }
    REQUIRE(bwtest::settingsInScratch(FreshGradientSettings::dir()));
    {
        const auto s = appSettings();
        CHECK(s->value(QStringLiteral("gradient/shape")).toString() == QStringLiteral("radial"));
        CHECK(s->value(QStringLiteral("gradient/banding")).toString() == QStringLiteral("bayer"));
        CHECK(s->value(QStringLiteral("gradient/from")).toInt() == 2);
        CHECK(s->value(QStringLiteral("gradient/to")).toInt() == 9);
    }
    MainWindow w;
    GradientTool* t = useGradient(w);
    CHECK(t->shape() == GradientShape::Radial);
    CHECK(t->banding() == GradientBanding::Bayer);
    CHECK(t->fromRung() == 2);
    CHECK(t->toRung() == 9);
    auto* dock = w.findChild<ToolOptions*>();
    REQUIRE(dock);
    CHECK(dock->gradientShapeBox()->currentData().toInt() == int(GradientShape::Radial));
    CHECK(dock->gradientBandingBox()->currentData().toInt() == int(GradientBanding::Bayer));
    CHECK(dock->gradientFromBox()->value() == 2);
    CHECK(dock->gradientToBox()->value() == 9);

    // nonsense in the file reads as the defaults' kind of value
    appSettings()->setValue(QStringLiteral("gradient/shape"), QStringLiteral("spiral"));
    appSettings()->setValue(QStringLiteral("gradient/banding"), QStringLiteral("plaid"));
    appSettings()->setValue(QStringLiteral("gradient/from"), -4);
    MainWindow again;
    auto* t2 = qobject_cast<GradientTool*>(again.tools()->find(QStringLiteral("gradient")));
    REQUIRE(t2);
    CHECK(t2->shape() == GradientShape::Linear);
    CHECK(t2->banding() == GradientBanding::Cells);
    CHECK(t2->fromRung() == 0);
}

TEST_CASE("a change of shape or of one rung in Tool Options keeps the other rungs a short ramp clamps", "[gradient][settings]") {
    FreshGradientSettings fresh;
    MainWindow w;
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    auto* dock = w.findChild<ToolOptions*>();
    REQUIRE(dock);
    const Ramp sunset = *findRamp("sunset"), grass = *findRamp("grass");
    REQUIRE(sunset.topRung() == 20);
    REQUIRE(grass.topRung() == 12);
    const auto kept = [](const char* key) { return appSettings()->value(QLatin1String("gradient/") + key); };

    // sunset To 20, then grass shows it as 12; a shape change there writes
    // the shape alone
    v->setRamp(sunset);
    dock->gradientFromBox()->setValue(18);
    dock->gradientToBox()->setValue(20);
    REQUIRE(t->fromRung() == 18);
    REQUIRE(t->toRung() == 20);
    v->setRamp(grass);
    CHECK(dock->gradientFromBox()->value() == 12);
    CHECK(dock->gradientToBox()->value() == 12);
    dock->gradientShapeBox()->setCurrentIndex(dock->gradientShapeBox()->findData(int(GradientShape::Radial)));
    CHECK(t->shape() == GradientShape::Radial);
    CHECK(t->fromRung() == 18);
    CHECK(t->toRung() == 20);
    v->setRamp(sunset);
    CHECK(dock->gradientFromBox()->value() == 18);
    CHECK(dock->gradientToBox()->value() == 20);
    CHECK(kept("shape").toString() == QStringLiteral("radial"));
    CHECK(kept("from").toInt() == 18);
    CHECK(kept("to").toInt() == 20);

    // an edit of one rung on grass writes that rung alone
    v->setRamp(grass);
    dock->gradientToBox()->setValue(5);
    CHECK(t->fromRung() == 18);
    CHECK(t->toRung() == 5);
    dock->gradientFromBox()->setValue(2);
    CHECK(t->fromRung() == 2);
    CHECK(t->toRung() == 5);
    dock->gradientToBox()->setValue(12);
    v->setRamp(sunset);
    dock->gradientFromBox()->setValue(19);
    v->setRamp(grass);
    dock->gradientShapeBox()->setCurrentIndex(dock->gradientShapeBox()->findData(int(GradientShape::Linear)));
    v->setRamp(sunset);
    CHECK(dock->gradientFromBox()->value() == 19);
    CHECK(dock->gradientToBox()->value() == 12);
    CHECK(kept("shape").toString() == QStringLiteral("linear"));
    CHECK(kept("from").toInt() == 19);
    CHECK(kept("to").toInt() == 12);
}

namespace {

// The lint's reads for a gradient drag on a blank 400 × h canvas, a press in
// a 20 × 10 selection and `moves` moves of the end back and forth between
// two cells, the tool's added() read each time as the status line reads it:
// the press and first move (the first preview), then each move after.
struct DragReads {
    long long first = 0;
    std::vector<long long> moves;
};

DragReads lintReads(int h, int moves) {
    MainWindow w;
    if (!w.isVisible())
        REQUIRE(bwtest::showExposed(&w));
    AnsiDocument doc;
    doc.canvas = Canvas(400, h);
    w.document()->replace(std::move(doc), QString());
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    v->setSelection(Selection(CellRect{10, 5, 20, 10}));
    const QPoint from(12, 7), ends[] = {QPoint(26, 12), QPoint(27, 13)};
    DragReads reads;
    const long long start = lint::cellsRead();
    bwtest::systemMouse(v, QEvent::MouseButtonPress, centre(v, from), Qt::LeftButton, Qt::LeftButton);
    bwtest::systemMouse(v, QEvent::MouseMove, centre(v, ends[1]), Qt::NoButton, Qt::LeftButton);
    reads.first = lint::cellsRead() - start;
    REQUIRE(t->dragging());
    REQUIRE_FALSE(t->pending().empty());
    for (int i = 0; i < moves; ++i) {
        const long long before = lint::cellsRead();
        bwtest::systemMouse(v, QEvent::MouseMove, centre(v, ends[i & 1]), Qt::NoButton, Qt::LeftButton);
        (void)t->added();
        reads.moves.push_back(lint::cellsRead() - before);
        REQUIRE(t->pending().changes.size() <= 200);
    }
    bwtest::systemMouse(v, QEvent::MouseButtonRelease, centre(v, ends[(moves - 1) & 1]), Qt::LeftButton,
                        Qt::NoButton);
    CHECK(w.document()->undoStack()->count() == 1);
    return reads;
}

} // namespace

TEST_CASE("a gradient drag reads the whole canvas for the lint once, at its first preview", "[gradient][lint]") {
    FreshGradientSettings fresh;
    // After the first preview a move judges the lint a change at a time
    // (StrokeLint), which costs the rows and columns through the 20 × 10
    // fill and the two either side of them (LadderIndex), read once to put
    // the last preview back and once for the next: 24 columns down and 14
    // rows across, some ten reads a cell. A whole-canvas pass a move is
    // 2.5 million cells.
    const DragReads shorter = lintReads(1000, 20), tall = lintReads(2000, 20);
    const long long most = *std::max_element(tall.moves.begin(), tall.moves.end());
    const long long mostShorter = *std::max_element(shorter.moves.begin(), shorter.moves.end());
    INFO("first preview " << tall.first << ", most a move " << most << " on 400x2000; first preview "
                          << shorter.first << ", most a move " << mostShorter << " on 400x1000");
    CHECK(most > 0);
    CHECK(most * 20 < tall.first);
    const auto lines = [](int h) { return 24LL * h + 14LL * 400; };
    CHECK(most < 16 * lines(2000));
    CHECK(mostShorter < 16 * lines(1000));
    // a thousand rows more add to a move only the fill's columns' length
    CHECK(most - mostShorter < 16 * (lines(2000) - lines(1000)));
    CHECK(most - mostShorter < 1000LL * 400);
}

// The gradient drag's caches (issue #121): the options and the lint guard
// it takes at the press or the first preview, and the right button's
// reversal. Each case below changes what one of them was taken from while a
// drag is held, and checks the drag against a fresh rampGradient on the
// layer and settings as they are now.
namespace {

const CellRect kBox{3, 1, 34, 8};
const QPoint kFrom(4, 2);

// What a fresh rampGradient makes of a drag from `from` to `to` on the
// active layer, with the view's ramp and selection and the layer's lock as
// they are now, and what it adds to the lint.
struct Fresh {
    CellEdit edit;
    std::vector<lint::LadderFinding> added;
};

Fresh fresh(MainWindow& w, QPoint from, QPoint to, int fromRung, int toRung,
            GradientShape shape = GradientShape::Linear) {
    const Document* doc = w.document();
    const Canvas& c = doc->layerCanvas();
    StrokeOptions o = layerStrokeOptions(*doc->active());
    o.selection = selectionMask(w.canvasView()->selection(), c.width(), c.height());
    o.ice = doc->ansi().ice;
    Gradient g;
    g.shape = shape;
    g.x0 = from.x(), g.y0 = from.y(), g.x1 = to.x(), g.y1 = to.y();
    g.fromRung = fromRung, g.toRung = toRung;
    Fresh f;
    f.edit = rampGradient(c, w.canvasView()->ramp(), g, o, &f.added);
    return f;
}

Canvas field(const Ramp& ramp, int w = kW, int h = kH) {
    Canvas c(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            c.at(x, y) = rungCell(ramp, kRungsPerStep);
    return c;
}

// The edit that makes the active layer a field of the ramp's second solid
// rung.
CellEdit fieldEdit(const Document& doc, const Ramp& ramp) {
    CellEdit e;
    const Canvas& c = doc.layerCanvas();
    const Canvas f = field(ramp, c.width(), c.height());
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x)
            e.changes.push_back({x, y, c.at(x, y), f.at(x, y)});
    return e;
}

// An end for a drag from kFrom in kBox on a field of the ramp's second
// solid rung whose slanted fill adds lint findings (rampGradient's
// documented L).
QPoint slantedEnd(const Ramp& ramp, int fromRung, int toRung) {
    const Canvas c = field(ramp);
    StrokeOptions o;
    o.selection = selectionMask(Selection(kBox), kW, kH);
    for (int dy = 1; dy < 6; ++dy)
        for (int x1 = 20; x1 < 36; ++x1) {
            Gradient g;
            g.x0 = kFrom.x(), g.y0 = kFrom.y(), g.x1 = x1, g.y1 = kFrom.y() + dy;
            g.fromRung = fromRung, g.toRung = toRung;
            std::vector<lint::LadderFinding> added;
            rampGradient(c, ramp, g, o, &added);
            if (!added.empty())
                return QPoint(x1, kFrom.y() + dy);
        }
    FAIL("no slanted drag adds a finding on " << ramp.name);
    return {};
}

// A press at `from` and one move to `to`, held.
void hold(CanvasView* v, QPoint from, QPoint to, Qt::MouseButton button = Qt::LeftButton) {
    bwtest::systemMouse(v, QEvent::MouseButtonPress, centre(v, from), button, button);
    bwtest::systemMouse(v, QEvent::MouseMove, centre(v, to), Qt::NoButton, button);
}

} // namespace

TEST_CASE("a selection change mid-drag redoes the gradient in the new selection and judges it there",
          "[gradient][lint]") {
    FreshGradientSettings fresh_;
    MainWindow w;
    blank(w);
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    const Ramp steel = *findRamp("steel");
    v->setRamp(steel);
    const QPoint to = slantedEnd(steel, t->fromRung(), t->toRung());
    REQUIRE(w.document()->edit(fieldEdit(*w.document(), steel)));
    const Canvas start = w.document()->canvas();

    // no selection: the fill covers the field and adds nothing
    hold(v, kFrom, to);
    REQUIRE(t->dragging());
    Fresh want = fresh(w, kFrom, to, t->fromRung(), t->toRung());
    CHECK(t->pending().changes == want.edit.changes);
    CHECK(want.added.empty());
    CHECK(t->added().empty());

    // a box: only its cells, and the L the fill makes against the field
    v->setSelection(Selection(kBox));
    REQUIRE(t->dragging());
    want = fresh(w, kFrom, to, t->fromRung(), t->toRung());
    CHECK(t->pending().changes == want.edit.changes);
    for (const CellChange& c : t->pending().changes)
        CHECK(kBox.contains(c.x, c.y));
    CHECK_FALSE(want.added.empty());
    CHECK(t->added() == want.added);
    CHECK(t->status().contains(QStringLiteral("adds %1 lint finding").arg(want.added.size())));

    // and back to the whole canvas
    v->setSelection(Selection());
    want = fresh(w, kFrom, to, t->fromRung(), t->toRung());
    CHECK(t->pending().changes == want.edit.changes);
    CHECK(t->added().empty());
    release(v, to);
    CHECK(sameCells(w.document()->canvas(), applied(start, want.edit)));
}

TEST_CASE("a ramp, rung or shape change mid-drag redoes the gradient and judges it on the new ramp",
          "[gradient][lint]") {
    FreshGradientSettings fresh_;
    MainWindow w;
    blank(w);
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    const Ramp fire = *findRamp("fire"), steel = *findRamp("steel");
    const QPoint to = slantedEnd(fire, t->fromRung(), t->toRung());
    v->setRamp(fire);
    REQUIRE(w.document()->edit(fieldEdit(*w.document(), fire)));
    v->setSelection(Selection(kBox));

    // A steel fill on the fire field: the guard taken at the first preview
    // reads it on steel's ladder.
    v->setRamp(steel);
    hold(v, kFrom, to);
    REQUIRE(t->dragging());
    Fresh want = fresh(w, kFrom, to, t->fromRung(), t->toRung());
    CHECK(t->pending().changes == want.edit.changes);
    CHECK(t->added() == want.added);

    // on fire the fill makes an L with the field, and the guard reads it
    v->setRamp(fire);
    REQUIRE(t->dragging());
    want = fresh(w, kFrom, to, t->fromRung(), t->toRung());
    CHECK(t->pending().changes == want.edit.changes);
    for (const CellChange& c : t->pending().changes)
        CHECK(rungOf(fire, c.after));
    CHECK_FALSE(want.added.empty());
    CHECK(t->added() == want.added);

    // new rungs
    t->setRungs(1, 7);
    REQUIRE(t->dragging());
    want = fresh(w, kFrom, to, 1, 7);
    CHECK(t->pending().changes == want.edit.changes);
    CHECK(t->added() == want.added);

    // a new shape
    t->setShape(GradientShape::Radial);
    REQUIRE(t->dragging());
    want = fresh(w, kFrom, to, 1, 7, GradientShape::Radial);
    CHECK(t->pending().changes == want.edit.changes);
    CHECK(t->added() == want.added);

    const Canvas start = w.document()->canvas();
    release(v, to);
    CHECK(sameCells(w.document()->canvas(), applied(start, want.edit)));
}

TEST_CASE("a layer switch mid-drag lands the gradient on the layer it was on, and the next drag reads the new one",
          "[gradient][layers][lint]") {
    FreshGradientSettings fresh_;
    MainWindow w;
    blank(w);
    Document* doc = w.document();
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    const Ramp steel = *findRamp("steel");
    v->setRamp(steel);
    const QPoint to = slantedEnd(steel, t->fromRung(), t->toRung());
    const LayerId bottom = doc->activeLayer();
    const LayerId top = doc->addLayer(LayerKind::Cells);
    REQUIRE(top);
    REQUIRE(doc->edit(fieldEdit(*doc, steel)));
    const Canvas topCells = doc->layerCanvas();
    REQUIRE(doc->setActiveLayer(bottom));
    v->setSelection(Selection(kBox));
    const int steps = doc->undoStack()->count();

    // a drag on the blank bottom layer, then the top layer made active
    hold(v, kFrom, to);
    REQUIRE(t->dragging());
    const Fresh onBottom = fresh(w, kFrom, to, t->fromRung(), t->toRung());
    CHECK(t->pending().changes == onBottom.edit.changes);
    CHECK(onBottom.added.empty());
    const Canvas bottomStart = doc->layerCanvas();
    REQUIRE(doc->setActiveLayer(top));
    CHECK_FALSE(t->dragging());
    CHECK(t->pending().empty());
    CHECK(t->added().empty());
    CHECK(doc->undoStack()->count() == steps + 1);
    CHECK(sameCells(doc->layers().find(bottom)->cells, applied(bottomStart, onBottom.edit)));
    CHECK(sameCells(doc->layers().find(top)->cells, topCells));
    release(v, to);
    CHECK(doc->undoStack()->count() == steps + 1);

    // the same drag on the top layer's field is judged on that field
    hold(v, kFrom, to);
    REQUIRE(t->dragging());
    const Fresh onTop = fresh(w, kFrom, to, t->fromRung(), t->toRung());
    CHECK(t->pending().changes == onTop.edit.changes);
    CHECK_FALSE(onTop.added.empty());
    CHECK(t->added() == onTop.added);
    release(v, to);
    CHECK(sameCells(doc->layers().find(top)->cells, applied(topCells, onTop.edit)));
}

TEST_CASE("undo mid-drag ends the gradient drag, and the next drag reads the canvas undo left", "[gradient][lint]") {
    FreshGradientSettings fresh_;
    MainWindow w;
    blank(w);
    Document* doc = w.document();
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    const Ramp steel = *findRamp("steel");
    v->setRamp(steel);
    const QPoint to = slantedEnd(steel, t->fromRung(), t->toRung());
    REQUIRE(doc->edit(fieldEdit(*doc, steel)));
    v->setSelection(Selection(kBox));

    hold(v, kFrom, to);
    REQUIRE(t->dragging());
    const Fresh onField = fresh(w, kFrom, to, t->fromRung(), t->toRung());
    REQUIRE_FALSE(onField.added.empty());
    CHECK(t->added() == onField.added);

    // Edit > Undo takes the field away and ends the drag; nothing lands
    act(w, QStringLiteral("undo"))->trigger();
    CHECK(doc->undoStack()->index() == 0);
    CHECK(sameCells(doc->canvas(), Canvas(kW, kH)));
    CHECK_FALSE(t->dragging());
    CHECK(t->pending().empty());
    CHECK(t->added().empty());
    release(v, to);
    CHECK(sameCells(doc->canvas(), Canvas(kW, kH)));
    CHECK(doc->undoStack()->index() == 0);

    // the same drag on the blank canvas adds nothing
    hold(v, kFrom, to);
    REQUIRE(t->dragging());
    const Fresh onBlank = fresh(w, kFrom, to, t->fromRung(), t->toRung());
    CHECK(t->pending().changes == onBlank.edit.changes);
    CHECK(onBlank.added.empty());
    CHECK(t->added() == onBlank.added);
    release(v, to);
    CHECK(sameCells(doc->canvas(), applied(Canvas(kW, kH), onBlank.edit)));
}

TEST_CASE("a document replaced mid-drag ends the gradient drag, and the next drag reads the new document",
          "[gradient][lint]") {
    FreshGradientSettings fresh_;
    MainWindow w;
    blank(w);
    Document* doc = w.document();
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    const Ramp steel = *findRamp("steel");
    v->setRamp(steel);
    const QPoint to = slantedEnd(steel, t->fromRung(), t->toRung());
    AnsiDocument withField;
    withField.canvas = field(steel);
    doc->replace(std::move(withField), QString());
    v->setSelection(Selection(kBox));

    hold(v, kFrom, to);
    REQUIRE(t->dragging());
    const Fresh onField = fresh(w, kFrom, to, t->fromRung(), t->toRung());
    REQUIRE_FALSE(onField.added.empty());
    CHECK(t->added() == onField.added);

    // a blank document the same size, as File > New makes one
    AnsiDocument same;
    same.canvas = Canvas(kW, kH);
    doc->replace(std::move(same), QString());
    CHECK_FALSE(t->dragging());
    CHECK(t->pending().empty());
    CHECK(t->added().empty());
    release(v, to);
    CHECK(sameCells(doc->canvas(), Canvas(kW, kH)));
    CHECK(doc->undoStack()->count() == 0);

    v->setSelection(Selection(kBox));
    hold(v, kFrom, to);
    REQUIRE(t->dragging());
    const Fresh onBlank = fresh(w, kFrom, to, t->fromRung(), t->toRung());
    CHECK(t->pending().changes == onBlank.edit.changes);
    CHECK(onBlank.added.empty());
    CHECK(t->added() == onBlank.added);

    // and one of another size, mid-drag again
    AnsiDocument smaller;
    smaller.canvas = field(steel, 30, 8);
    doc->replace(std::move(smaller), QString());
    CHECK_FALSE(t->dragging());
    release(v, to);
    REQUIRE(doc->canvas().width() == 30);
    const QPoint end(20, 6);
    hold(v, QPoint(2, 1), end);
    REQUIRE(t->dragging());
    const Fresh onSmaller = fresh(w, QPoint(2, 1), end, t->fromRung(), t->toRung());
    CHECK(t->pending().changes == onSmaller.edit.changes);
    CHECK(t->added() == onSmaller.added);
    release(v, end);
    CHECK(doc->undoStack()->count() == 1);
}

TEST_CASE("the right button's reversal outlives a settings change mid-drag and ends with the drag", "[gradient]") {
    FreshGradientSettings fresh_;
    MainWindow w;
    blank(w);
    CanvasView* v = w.canvasView();
    GradientTool* t = useGradient(w);
    t->setRungs(2, 9);
    const QPoint from(2, 4), to(37, 6);

    hold(v, from, to, Qt::RightButton);
    REQUIRE(t->dragging());
    CHECK(t->pending().changes == fresh(w, from, to, 9, 2).edit.changes);
    // new rungs, a new ramp and a new selection keep it reversed
    t->setRungs(1, 7);
    CHECK(t->pending().changes == fresh(w, from, to, 7, 1).edit.changes);
    v->setRamp(*findRamp("fire"));
    CHECK(t->pending().changes == fresh(w, from, to, 7, 1).edit.changes);
    v->setSelection(Selection(CellRect{1, 1, 38, 8}));
    const Fresh reversed = fresh(w, from, to, 7, 1);
    CHECK(t->pending().changes == reversed.edit.changes);
    const Canvas start = w.document()->canvas();
    release(v, to, Qt::RightButton);
    CHECK(sameCells(w.document()->canvas(), applied(start, reversed.edit)));

    // the next left drag runs the rungs as set
    hold(v, from, to);
    REQUIRE(t->dragging());
    CHECK(t->pending().changes == fresh(w, from, to, 1, 7).edit.changes);
    release(v, to);

    // and so does one after a right drag dropped with Esc
    hold(v, from, to, Qt::RightButton);
    CHECK(t->pending().changes == fresh(w, from, to, 7, 1).edit.changes);
    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    CHECK(t->keyPress(&esc));
    CHECK_FALSE(t->dragging());
    release(v, to, Qt::RightButton);
    hold(v, from, to);
    REQUIRE(t->dragging());
    CHECK(t->pending().changes == fresh(w, from, to, 1, 7).edit.changes);
    release(v, to);
}

namespace {

// What each move of a gradient drag costs on a blank w × h canvas, with or
// without a selection: a press at (12, 7), a first move, then `moves` moves
// of the end back and forth between (26, 12) and (27, 13), the tool's
// added() read each time as the status line reads it. The lint's reads
// (lint::cellsRead) and the fill's cell visits (gradientCellsVisited), the
// most of any move after the first preview.
struct MoveCost {
    long long lint = 0, fill = 0;
};

MoveCost moveCost(int w, int h, bool selection, int moves = 10) {
    MainWindow win;
    if (!win.isVisible())
        REQUIRE(bwtest::showExposed(&win));
    AnsiDocument doc;
    doc.canvas = Canvas(w, h);
    win.document()->replace(std::move(doc), QString());
    CanvasView* v = win.canvasView();
    GradientTool* t = useGradient(win);
    if (selection)
        v->setSelection(Selection(CellRect{10, 5, 20, 10}));
    const QPoint from(12, 7), ends[] = {QPoint(26, 12), QPoint(27, 13)};
    hold(v, from, ends[1]);
    REQUIRE(t->dragging());
    REQUIRE_FALSE(t->pending().empty());
    MoveCost most;
    for (int i = 0; i < moves; ++i) {
        const long long lint = lint::cellsRead(), fill = gradientCellsVisited();
        bwtest::systemMouse(v, QEvent::MouseMove, centre(v, ends[i & 1]), Qt::NoButton, Qt::LeftButton);
        (void)t->added();
        most.lint = std::max(most.lint, lint::cellsRead() - lint);
        most.fill = std::max(most.fill, gradientCellsVisited() - fill);
    }
    release(v, ends[(moves - 1) & 1]);
    CHECK(win.document()->undoStack()->count() == 1);
    return most;
}

} // namespace

TEST_CASE("on a blank canvas a gradient drag's move costs what its selection holds, and the lint only what its lines cross",
          "[gradient][lint]") {
    FreshGradientSettings fresh_;
    // In a 20 x 10 selection the fill lays out and settles only the box the
    // selection's cells take, so on a blank canvas a move costs the same on
    // 40 rows as on 120 (on a field the clamp's walks reach past the box:
    // test_gradient.cpp).
    // The lint guard rereads each changed row and column end to end
    // (LadderIndex), so its reads grow by the 20 columns' length, some 250 a
    // row; held here so that cost can't grow unseen.
    const MoveCost shortSel = moveCost(80, 40, true), tallSel = moveCost(80, 120, true);
    INFO("20x10 selection: 80x40 lint " << shortSel.lint << " fill " << shortSel.fill << "; 80x120 lint "
                                        << tallSel.lint << " fill " << tallSel.fill);
    CHECK(shortSel.fill > 0);
    CHECK(tallSel.fill == shortSel.fill);
    CHECK(tallSel.fill < 10 * 200);
    CHECK(shortSel.lint < 30000);
    CHECK(tallSel.lint < 50000);
    CHECK(tallSel.lint - shortSel.lint < 300 * 80);
    // With no selection every cell is painted and every row and column
    // changes, so a move is a whole-canvas pass for both.
    const MoveCost shortAll = moveCost(80, 40, false), tallAll = moveCost(80, 120, false);
    INFO("no selection: 80x40 lint " << shortAll.lint << " fill " << shortAll.fill << "; 80x120 lint "
                                     << tallAll.lint << " fill " << tallAll.fill);
    CHECK(shortAll.fill <= 6 * 80 * 40);
    CHECK(tallAll.fill <= 6 * 80 * 120);
    CHECK(shortAll.lint < 50 * 80 * 40);
    CHECK(tallAll.lint < 50 * 80 * 120);
}

TEST_CASE("measure: gradient move cost", "[gradient][.measure]") {
    FreshGradientSettings fresh_;
    for (const bool sel : {true, false})
        for (const auto& [w, h] : {std::pair{80, 40}, std::pair{80, 120}, std::pair{160, 120}, std::pair{400, 1000}}) {
            const MoveCost c = moveCost(w, h, sel);
            WARN((sel ? "20x10 selection " : "no selection ") << w << "x" << h << ": lint " << c.lint << " fill "
                                                              << c.fill);
        }
}
