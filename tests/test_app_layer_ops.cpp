// Layer > Duplicate Layer and Layer > Merge Down (PLAN §5, #727): a copy of
// any kind of layer, and a merge that keeps the composite, each one undo
// step that undo puts back exactly; the menu items' enabled state.

#include "canvas_view.h"
#include "document.h"
#include "main_window.h"
#include "select_tool.h"
#include "tool.h"
#include "undo_stack.h"
#include "util.h"

#include "blockwright/composite.h"
#include "blockwright/generator.h"
#include "blockwright/layer.h"
#include "blockwright/project.h"
#include "blockwright/style_draw.h"
#include "blockwright/text.h"
#include "blockwright/text_style.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QImage>
#include <QKeyEvent>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QStatusBar>

#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace bw;

namespace {

QAction* act(MainWindow& w, const char* name) {
    auto* a = w.findChild<QAction*>(QString::fromLatin1(name));
    REQUIRE(a);
    return a;
}

Cell cell(char32_t ch, int fg, int bg) { return Cell{ch, Color::indexed(fg), Color::indexed(bg)}; }

// An opaque 8x4 background of '.' on blue.
Layer background() {
    Layer bg = makeLayer(LayerKind::Cells, 8, 4, "Background");
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 8; ++x)
            bg.cells.at(x, y) = cell(U'.', Grey, Blue);
    return bg;
}

// A cells layer `w` x `h` at (x, y), all opaque or with its left column
// transparent, the rest letters in two colours.
Layer letters(const std::string& name, int w, int h, int x, int y, bool holes = false) {
    Layer l = makeLayer(LayerKind::Cells, w, h, name, x, y);
    for (int cy = 0; cy < h; ++cy)
        for (int cx = 0; cx < w; ++cx)
            l.cells.at(cx, cy) = (holes && cx == 0) ? transparentCell()
                                                    : cell(U'a' + char32_t(cx + cy * w), (cx & 1) ? Yellow : White,
                                                           (cy & 1) ? Red : Green);
    return l;
}

// A generator layer's spec, as the bars generator's.
std::string barsSpec() { return bwtest::readFile(bwtest::dataDir() / "generators" / "bars" / "generator.json"); }

// Loads `layers` (bottom first) on an 8x4 canvas, each generator layer with
// the bars spec and a script in its files; the top layer is active. Their
// ids, in the same order.
std::vector<LayerId> load(MainWindow& w, std::vector<Layer> layers) {
    project::Project p;
    p.layers = LayerStack(8, 4);
    std::vector<LayerId> ids;
    for (Layer& l : layers) {
        const bool generator = l.props.kind == LayerKind::Generator;
        ids.push_back(p.layers.add(std::move(l)));
        if (generator) {
            p.files[generator::directory(ids.back()) + "generator.json"] = barsSpec();
            p.files[generator::directory(ids.back()) + "gen.sh"] = "echo";
        }
    }
    w.document()->replace(std::move(p), {}, FileForm::ProjectZip);
    REQUIRE(w.document()->setActiveLayer(ids.back()));
    return ids;
}

std::vector<Layer> layersOf(const Document* doc) { return doc->layers().layers(); }

std::shared_ptr<const std::string> redPng() {
    QImage image(4, 4, QImage::Format_RGB32);
    image.fill(Qt::red);
    QByteArray bytes;
    QBuffer out(&bytes);
    REQUIRE(out.open(QIODevice::WriteOnly));
    REQUIRE(image.save(&out, "PNG"));
    return std::make_shared<const std::string>(bytes.toStdString());
}

TextSource hi() {
    TextSource s;
    s.text = U"Hi";
    s.wrapWidth = TextSource::kMaxWrapWidth;
    return s;
}

// Counts commandAboutToPush and layersAboutToChange while it lives.
struct Announcements {
    int pushing = 0, changing = 0;
    QMetaObject::Connection a, b;
    explicit Announcements(Document* doc) {
        a = QObject::connect(doc, &Document::commandAboutToPush, doc, [this] { ++pushing; });
        b = QObject::connect(doc, &Document::layersAboutToChange, doc, [this] { ++changing; });
    }
    ~Announcements() {
        QObject::disconnect(a);
        QObject::disconnect(b);
    }
    Announcements(const Announcements&) = delete;
    Announcements& operator=(const Announcements&) = delete;
};

// Counts the document's change signals while it lives.
struct Changes {
    int layers = 0, cells = 0, active = 0;
    std::vector<QMetaObject::Connection> c;
    explicit Changes(Document* doc) {
        c.push_back(QObject::connect(doc, &Document::layersChanged, doc, [this] { ++layers; }));
        c.push_back(QObject::connect(doc, &Document::cellsChanged, doc, [this] { ++cells; }));
        c.push_back(QObject::connect(doc, &Document::activeLayerChanged, doc, [this] { ++active; }));
    }
    ~Changes() {
        for (const auto& k : c)
            QObject::disconnect(k);
    }
    Changes(const Changes&) = delete;
    Changes& operator=(const Changes&) = delete;
};

// Merges the active layer, checking the composite stays and the step
// undoes and redoes exactly, each as one change of the stack that redraws
// nothing (#753); the merged layer.
Layer mergeKeepsComposite(MainWindow& w) {
    Document* doc = w.document();
    UndoStack* undo = doc->undoStack();
    const std::vector<Layer> before = layersOf(doc);
    const Canvas shown = doc->canvas();
    const LayerId upper = doc->activeLayer();
    const std::size_t at = *doc->layers().indexOf(upper);
    REQUIRE(at > 0);
    const LayerId lower = before[at - 1].props.id;
    const int steps = undo->count();
    Announcements said(doc);
    // one layersChanged, no cells redrawn and the lower layer made active,
    // with no state between the upper layer gone and the lower one merged
    const auto once = [&](auto&& step) {
        Changes changes(doc);
        step();
        CHECK(changes.layers == 1);
        CHECK(changes.cells == 0);
        CHECK(changes.active == 1);
    };

    QString why;
    bool merged0 = false;
    once([&] { merged0 = doc->mergeDown(upper, &why); });
    INFO(why.toStdString());
    REQUIRE(merged0);
    CHECK(why.isEmpty());
    CHECK(said.pushing == 1);
    CHECK(undo->count() == steps + 1);
    CHECK(undo->text(undo->index() - 1) == QStringLiteral("Merge Down"));
    CHECK(doc->layers().size() == before.size() - 1);
    CHECK_FALSE(doc->layers().find(upper));
    CHECK(doc->activeLayer() == lower);
    CHECK(doc->canvas() == shown);
    CHECK(doc->isModified());
    const std::vector<Layer> after = layersOf(doc);
    const Layer merged = *doc->layers().find(lower);
    CHECK(merged.props.kind == LayerKind::Cells);
    CHECK(merged.props.name == before[at - 1].props.name);

    for (int round = 0; round < 2; ++round) {
        once([&] { undo->undo(); });
        CHECK(layersOf(doc) == before);
        CHECK(doc->activeLayer() == upper);
        CHECK(doc->canvas() == shown);
        once([&] { undo->redo(); });
        CHECK(layersOf(doc) == after);
        CHECK(doc->activeLayer() == lower);
        CHECK(doc->canvas() == shown);
    }
    return merged;
}

// Checks mergeDown refuses the active layer with a reason holding `words`,
// announcing nothing and pushing no step.
void mergeRefused(MainWindow& w, const char* words) {
    Document* doc = w.document();
    const std::vector<Layer> before = layersOf(doc);
    const int steps = doc->undoStack()->count();
    Announcements said(doc);
    QString why;
    CHECK_FALSE(doc->mergeDown(doc->activeLayer(), &why));
    INFO(why.toStdString());
    CHECK(why.contains(QString::fromUtf8(words)));
    CHECK(said.pushing == 0);
    CHECK(said.changing == 0);
    CHECK(doc->undoStack()->count() == steps);
    CHECK(layersOf(doc) == before);
}

// A left click in the middle of canvas cell (x, y).
void click(CanvasView* v, int x, int y) {
    const QPointF at = v->cellRect(QPoint(x, y)).center();
    for (const QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent e(type, at, v->mapToGlobal(at), Qt::LeftButton,
                      type == QEvent::MouseButtonPress ? Qt::MouseButtons(Qt::LeftButton) : Qt::NoButton,
                      Qt::NoModifier);
        QApplication::sendEvent(v, &e);
    }
}

void key(QWidget* w, int k, const QString& text = {}) {
    QKeyEvent press(QEvent::KeyPress, k, Qt::NoModifier, text);
    QApplication::sendEvent(w, &press);
    QKeyEvent release(QEvent::KeyRelease, k, Qt::NoModifier, text);
    QApplication::sendEvent(w, &release);
}

} // namespace

TEST_CASE("Duplicate Layer copies each kind of layer above it in one undo step", "[layers][duplicate]") {
    MainWindow w;
    Document* doc = w.document();
    UndoStack* undo = doc->undoStack();
    const LayerKind kind = GENERATE(LayerKind::Cells, LayerKind::Pixels, LayerKind::Text, LayerKind::Generator,
                                    LayerKind::Reference);
    INFO("kind: " << layerKindName(kind));

    Layer source;
    switch (kind) {
    case LayerKind::Cells: source = letters("Ink", 3, 2, 2, 1, true); break;
    case LayerKind::Pixels:
        source = makeLayer(LayerKind::Pixels, 4, 2, "Ink", 1, 1);
        source.cells.at(0, 0) = pixelLayerCell({Red, std::nullopt});
        source.cells.at(3, 1) = pixelLayerCell({Yellow, Cyan});
        break;
    case LayerKind::Text: source = makeTextLayer(hi(), "Ink", 1, 0); break;
    case LayerKind::Generator:
        source = letters("Ink", 4, 2, 0, 1);
        source.props.kind = LayerKind::Generator;
        break;
    case LayerKind::Reference:
        source = makeLayer(LayerKind::Reference, 8, 4, "Ink");
        source.props.reference = ReferenceImage{redPng(), 1, 2, 16, 8, 70};
        break;
    default: FAIL("a kind this test doesn't build");
    }
    source.props.alphaLocked = true;
    if (kind != LayerKind::Pixels && kind != LayerKind::Reference)
        source.props.mode = LayerMode::ColoursOnly;
    const std::vector<LayerId> ids = load(w, {background(), source});
    const LayerId src = ids[1];
    const Layer original = *doc->layers().find(src);
    const Canvas shown = doc->canvas();
    const auto keptBefore = doc->extras().files;
    REQUIRE(doc->canDuplicate(src));
    REQUIRE(act(w, "duplicateLayer")->isEnabled());
    Announcements said(doc);

    act(w, "duplicateLayer")->trigger();
    CHECK(said.pushing == 1);
    CHECK(undo->text(undo->index() - 1) == QStringLiteral("Duplicate Layer"));
    REQUIRE(doc->layers().size() == 3);
    const LayerId copy = doc->activeLayer();
    CHECK(copy != src);
    CHECK(*doc->layers().indexOf(copy) == 2);
    const Layer& dup = *doc->layers().find(copy);
    CHECK(dup.props.name == "Ink copy");
    LayerProperties expected = original.props;
    expected.id = copy;
    expected.name = "Ink copy";
    CHECK(dup.props == expected);
    CHECK(dup.cells == original.cells);
    CHECK(doc->canvas() == shown);  // an exact copy over the source hides nothing new
    if (kind == LayerKind::Generator) {
        CHECK(doc->keptFile(generator::directory(copy) + "generator.json") == barsSpec());
        CHECK(doc->keptFile(generator::directory(copy) + "gen.sh") == std::string("echo"));
        CHECK(doc->keptFile(generator::directory(src) + "generator.json") == barsSpec());
    } else {
        CHECK(doc->extras().files == keptBefore);
    }

    // a second copy of the source takes the next number
    doc->setActiveLayer(src);
    const LayerId second = doc->duplicateLayer(src);
    REQUIRE(second != 0);
    CHECK(doc->layers().find(second)->props.name == "Ink copy 2");
    CHECK(*doc->layers().indexOf(second) == 2);
    undo->undo();

    const std::vector<Layer> withCopy = layersOf(doc);
    undo->undo();
    CHECK(doc->layers().size() == 2);
    CHECK(*doc->layers().find(src) == original);
    CHECK(doc->activeLayer() == src);
    CHECK(doc->extras().files == keptBefore);
    undo->redo();
    CHECK(layersOf(doc) == withCopy);
    CHECK(doc->activeLayer() == copy);
    if (kind == LayerKind::Generator)
        CHECK(doc->keptFile(generator::directory(copy) + "generator.json") == barsSpec());
}

TEST_CASE("Duplicate Layer is refused for no layer and at the layer limit", "[layers][duplicate]") {
    MainWindow w;
    Document* doc = w.document();
    Announcements said(doc);
    CHECK_FALSE(doc->canDuplicate(LayerId{999999}));
    CHECK(doc->duplicateLayer(LayerId{999999}) == 0);
    CHECK(said.pushing == 0);

    project::Project p;
    p.layers = LayerStack(2, 1);
    LayerId last = 0;
    for (std::size_t i = 0; i < project::kMaxLayers; ++i)
        last = p.layers.add(makeLayer(LayerKind::Cells, 2, 1));
    doc->replace(std::move(p), {}, FileForm::ProjectZip);
    REQUIRE(doc->setActiveLayer(last));
    CHECK_FALSE(doc->canDuplicate(last));
    CHECK_FALSE(act(w, "duplicateLayer")->isEnabled());
    const int steps = doc->undoStack()->count();
    CHECK(doc->duplicateLayer(last) == 0);
    CHECK(said.pushing == 0);
    CHECK(doc->undoStack()->count() == steps);
}

TEST_CASE("Merge Down merges cells layers into the composite they showed", "[layers][merge]") {
    MainWindow w;
    Document* doc = w.document();

    SECTION("an upper layer inside the lower one") {
        load(w, {background(), letters("Top", 3, 2, 2, 1, true)});
        const Layer merged = mergeKeepsComposite(w);
        CHECK(merged.props.x == 0);
        CHECK(merged.props.y == 0);
        CHECK(merged.width() == 8);
        CHECK(merged.height() == 4);
        CHECK(merged.cells.at(3, 1) == cell(U'b', Yellow, Green));
        CHECK(merged.cells.at(2, 1) == cell(U'.', Grey, Blue));  // through the upper layer's hole
    }
    SECTION("layers apart grow the lower one to cover both") {
        const std::vector<LayerId> ids =
            load(w, {background(), letters("Low", 3, 2, 0, 0, true), letters("High", 2, 2, 5, 2)});
        Layer low = *doc->layers().find(ids[1]);
        const Layer merged = mergeKeepsComposite(w);
        CHECK(merged.props.id == ids[1]);
        CHECK(merged.props.x == 0);
        CHECK(merged.props.y == 0);
        CHECK(merged.width() == 7);
        CHECK(merged.height() == 4);
        CHECK(merged.cells.at(0, 0).transparent);  // the lower layer's hole stays one
        CHECK(merged.cells.at(4, 3).transparent);  // in neither layer
        CHECK(merged.cells.at(1, 0) == low.cells.at(1, 0));
        CHECK(merged.cells.at(6, 3) == cell(U'd', Yellow, Red));
    }
    SECTION("an upper layer past the canvas keeps its cells off the canvas") {
        const std::vector<LayerId> ids =
            load(w, {background(), letters("Low", 4, 2, 2, 2), letters("High", 3, 3, 6, -1)});
        const Layer merged = mergeKeepsComposite(w);
        CHECK(merged.props.x == 2);
        CHECK(merged.props.y == -1);
        CHECK(merged.width() == 7);
        CHECK(merged.height() == 5);
        CHECK(merged.cells.at(6, 0) == cell(U'c', White, Green));  // canvas (8, -1)
        (void)ids;
    }
    SECTION("the lower layer keeps its name, alpha lock and mode") {
        Layer low = letters("Low", 8, 4, 0, 0);
        low.props.alphaLocked = true;
        low.props.mode = LayerMode::CharsOnly;
        Layer high = letters("High", 3, 2, 1, 1, true);
        high.props.mode = LayerMode::CharsOnly;
        load(w, {background(), low, high});
        const Layer merged = mergeKeepsComposite(w);
        CHECK(merged.props.alphaLocked);
        CHECK(merged.props.mode == LayerMode::CharsOnly);
    }
    SECTION("colours-only over colours-only") {
        Layer low = letters("Low", 8, 4, 0, 0, true);
        low.props.mode = LayerMode::ColoursOnly;
        Layer high = letters("High", 3, 2, 1, 1, true);
        high.props.mode = LayerMode::ColoursOnly;
        load(w, {background(), low, high});
        mergeKeepsComposite(w);
    }
}

TEST_CASE("Merge Down of a chars-only, colours-only or pixel layer onto opaque cells keeps the composite",
          "[layers][merge]") {
    MainWindow w;
    Document* doc = w.document();
    const int which = GENERATE(0, 1, 2);  // chars-only, colours-only, pixels
    const bool ice = GENERATE(true, false);
    INFO("which " << which << ", iCE " << ice);
    Layer high;
    if (which < 2) {
        high = letters("High", 3, 2, 1, 1, true);
        high.props.mode = which == 0 ? LayerMode::CharsOnly : LayerMode::ColoursOnly;
    } else {
        high = makeLayer(LayerKind::Pixels, 4, 3, "High", 2, 0);
        high.cells.at(0, 0) = pixelLayerCell({Red, std::nullopt});
        high.cells.at(1, 1) = pixelLayerCell({std::nullopt, Yellow});
        high.cells.at(3, 2) = pixelLayerCell({LightCyan, Magenta});
    }
    load(w, {background(), letters("Low", 8, 4, 0, 0), high});
    doc->setIce(ice);
    REQUIRE(doc->ansi().ice == ice);
    mergeKeepsComposite(w);
}

TEST_CASE("Merge Down bakes a text or generator layer into the cells below", "[layers][merge][bake]") {
    MainWindow w;
    Document* doc = w.document();
    SECTION("text") {
        const std::vector<LayerId> ids = load(w, {letters("Low", 8, 4, 0, 0), makeTextLayer(hi(), "Words", 1, 0)});
        const Layer text = *doc->layers().find(ids[1]);
        REQUIRE(text.width() == TextSource::kMaxWrapWidth);
        const Layer merged = mergeKeepsComposite(w);
        // the text layer's transparent margin doesn't grow the layer below
        CHECK(merged.props.x == 0);
        CHECK(merged.props.y == 0);
        CHECK(merged.width() >= 8);
        CHECK(merged.width() < 64);
        doc->undoStack()->undo();
        // undo gives the live text layer back
        const Layer* back = doc->layers().find(ids[1]);
        REQUIRE(back);
        CHECK(back->props.kind == LayerKind::Text);
        CHECK(back->props.text == text.props.text);
    }
    SECTION("generator") {
        Layer gen = letters("Bars", 4, 2, 2, 1, true);
        gen.props.kind = LayerKind::Generator;
        const std::vector<LayerId> ids = load(w, {letters("Low", 8, 4, 0, 0), gen});
        mergeKeepsComposite(w);
        // its files stay, as a deleted generator's do, so undo gives it back whole
        CHECK(doc->keptFile(generator::directory(ids[1]) + "generator.json") == barsSpec());
    }
}

TEST_CASE("Merge Down is disabled or refused where the merge couldn't keep the composite", "[layers][merge]") {
    MainWindow w;
    Document* doc = w.document();
    QAction* merge = act(w, "mergeDown");

    SECTION("the bottom layer") {
        load(w, {background()});
        CHECK_FALSE(merge->isEnabled());
        mergeRefused(w, "at the bottom");
    }
    SECTION("no such layer") {
        load(w, {background(), letters("High", 2, 2, 0, 0)});
        QString why;
        CHECK_FALSE(doc->mergeDown(LayerId{999999}, &why));
        CHECK(why == QStringLiteral("No layer to merge"));
    }
    SECTION("a hidden or locked layer, above or below") {
        const bool upper = GENERATE(true, false);
        const bool hide = GENERATE(true, false);
        const std::vector<LayerId> ids = load(w, {background(), letters("High", 2, 2, 0, 0)});
        const LayerId id = ids[upper ? 1 : 0];
        REQUIRE(merge->isEnabled());
        REQUIRE((hide ? doc->setLayerVisible(id, false) : doc->setLayerLocked(id, true)));
        CHECK_FALSE(merge->isEnabled());
        CHECK(merge->toolTip().contains(hide ? QStringLiteral("hidden") : QStringLiteral("locked")));
        mergeRefused(w, hide ? "hidden" : "locked");
        doc->undoStack()->undo();
        CHECK(merge->isEnabled());
    }
    SECTION("a reference layer has no cells") {
        Layer ref = makeLayer(LayerKind::Reference, 8, 4, "Picture");
        ref.props.reference = ReferenceImage{redPng(), 0, 0, 8, 8, 50};
        load(w, {background(), ref});
        CHECK_FALSE(merge->isEnabled());
        mergeRefused(w, "reference layer");
    }
    SECTION("a layer below that isn't plain cells") {
        Layer below;
        const int which = GENERATE(0, 1, 2);
        if (which == 0)
            below = makeTextLayer(hi(), "Words");
        else if (which == 1)
            below = makeLayer(LayerKind::Pixels, 8, 4, "Pixels");
        else {
            below = letters("Bars", 8, 4, 0, 0);
            below.props.kind = LayerKind::Generator;
        }
        load(w, {background(), below, letters("High", 2, 2, 0, 0)});
        CHECK_FALSE(merge->isEnabled());
        mergeRefused(w, "bake the layer below first");
    }
    SECTION("a chars-only or colours-only layer below takes only its own mode") {
        const LayerMode lowMode = GENERATE(LayerMode::CharsOnly, LayerMode::ColoursOnly);
        Layer low = letters("Low", 8, 4, 0, 0);
        low.props.mode = lowMode;
        Layer high = letters("High", 2, 2, 0, 0);
        high.props.mode = lowMode == LayerMode::CharsOnly ? LayerMode::ColoursOnly : LayerMode::CharsOnly;
        const LayerMode highMode = GENERATE_COPY(LayerMode::Normal, high.props.mode);
        high.props.mode = highMode;
        load(w, {background(), low, high});
        CHECK_FALSE(merge->isEnabled());
        mergeRefused(w, "chars-only or colours-only");
    }
    SECTION("pixels onto a chars-only layer") {
        Layer low = letters("Low", 8, 4, 0, 0);
        low.props.mode = LayerMode::CharsOnly;
        Layer px = makeLayer(LayerKind::Pixels, 2, 2, "Px");
        px.cells.at(0, 0) = pixelLayerCell({Red, Red});
        load(w, {background(), low, px});
        CHECK_FALSE(merge->isEnabled());
        mergeRefused(w, "chars-only or colours-only");
    }
    SECTION("a mode or pixel cell over a hole of a normal layer below is refused when it is triggered") {
        Layer high;
        const int which = GENERATE(0, 1, 2);
        if (which == 2) {
            high = makeLayer(LayerKind::Pixels, 2, 2, "High");
            high.cells.at(0, 1) = pixelLayerCell({Red, std::nullopt});
        } else {
            high = letters("High", 2, 2, 0, 0);
            high.props.mode = which == 0 ? LayerMode::CharsOnly : LayerMode::ColoursOnly;
        }
        // the lower layer's hole is its left column, under (0, 1)
        load(w, {background(), letters("Low", 8, 4, 0, 0, true), high});
        CHECK(merge->isEnabled());  // the menu doesn't read cells
        mergeRefused(w, "transparent cells");
        merge->trigger();
        CHECK(w.statusBar()->currentMessage().startsWith(QStringLiteral("Nothing merged: ")));
        CHECK(doc->layers().size() == 3);
    }
    SECTION("a pixel cell over an opaque cell, with holes only where it writes nothing, merges") {
        Layer high = makeLayer(LayerKind::Pixels, 2, 2, "High");
        high.cells.at(1, 1) = pixelLayerCell({Red, std::nullopt});
        load(w, {background(), letters("Low", 8, 4, 0, 0, true), high});
        mergeKeepsComposite(w);
    }
}

TEST_CASE("the Layer menu holds Duplicate Layer and Merge Down, with no shortcuts", "[layers][merge][duplicate]") {
    MainWindow w;
    Document* doc = w.document();
    QMenu* menu = nullptr;
    for (QAction* m : w.menuBar()->actions())
        if (m->text() == QStringLiteral("&Layer"))
            menu = m->menu();
    REQUIRE(menu);
    for (const char* name : {"duplicateLayer", "mergeDown"}) {
        INFO(name);
        QAction* a = act(w, name);
        CHECK(menu->actions().contains(a));
        CHECK(a->shortcut().isEmpty());
        CHECK_FALSE(a->toolTip().isEmpty());
    }
    // a new window has one layer: a copy but no merge
    CHECK(act(w, "duplicateLayer")->isEnabled());
    CHECK_FALSE(act(w, "mergeDown")->isEnabled());
    act(w, "duplicateLayer")->trigger();
    CHECK(doc->layers().size() == 2);
    CHECK(act(w, "mergeDown")->isEnabled());
    act(w, "mergeDown")->trigger();
    CHECK(doc->layers().size() == 1);
    CHECK(doc->undoStack()->text(doc->undoStack()->index() - 1) == QStringLiteral("Merge Down"));
    CHECK_FALSE(act(w, "mergeDown")->isEnabled());
    doc->undoStack()->undo();
    CHECK(act(w, "mergeDown")->isEnabled());
}

TEST_CASE("Duplicate Layer and Merge Down on the Text tool's empty new layer push nothing once it has gone",
          "[layers][merge][duplicate][text]") {
    MainWindow w;
    Document* doc = w.document();
    const std::size_t layers = doc->layers().size();
    const int steps = doc->undoStack()->count();
    const bool merge = GENERATE(false, true);
    act(w, "textTool")->trigger();
    REQUIRE(w.tools()->active()->id() == QStringLiteral("text"));
    click(w.canvasView(), 2, 1);
    key(w.canvasView(), Qt::Key_A, QStringLiteral("a"));
    key(w.canvasView(), Qt::Key_Backspace, QStringLiteral("\b"));
    // the edit's empty layer is active, and goes when a command is announced
    REQUIRE(doc->layers().size() == layers + 1);
    const LayerId empty = doc->activeLayer();
    REQUIRE(doc->layers().find(empty)->props.kind == LayerKind::Text);
    if (merge) {
        REQUIRE_FALSE(doc->mergeDownProblem(empty));
        QString why;
        CHECK_FALSE(doc->mergeDown(empty, &why));
        CHECK(why == QStringLiteral("No layer to merge"));
    } else {
        REQUIRE(doc->canDuplicate(empty));
        CHECK(doc->duplicateLayer(empty) == 0);
    }
    CHECK(doc->layers().size() == layers);
    CHECK_FALSE(doc->layers().find(empty));
    CHECK(doc->undoStack()->count() == steps);
}

namespace {

// Merges a layer can't make without changing the picture (review of #736):
// each is refused as one that would look different, the composite as it was.
void mergeLooksDifferent(MainWindow& w) {
    const Canvas shown = w.document()->canvas();
    mergeRefused(w, "look different");
    CHECK(w.document()->canvas() == shown);
    act(w, "mergeDown")->trigger();
    CHECK(w.statusBar()->currentMessage() ==
          QStringLiteral("Nothing merged: The result would look different"));
    CHECK(w.document()->canvas() == shown);
}

} // namespace

TEST_CASE("Merge Down of a text layer under a pixel layer is refused: the pixels would cover the text",
          "[layers][merge]") {
    MainWindow w;
    Document* doc = w.document();
    Layer top = makeLayer(LayerKind::Pixels, 8, 4, "Top");
    for (int x = 0; x < 8; ++x)
        top.cells.at(x, 0) = pixelLayerCell({LightCyan, Magenta});
    const std::vector<LayerId> ids =
        load(w, {letters("Low", 8, 4, 0, 0), makeTextLayer(hi(), "Words", 1, 0), top});
    // the pixels don't cover the text before the merge: every opaque text
    // cell on row 0 shows as the text layer has it
    const Layer& text = *doc->layers().find(ids[1]);
    int covered = 0;
    for (int x = 0; x < 8; ++x)
        if (const Cell* c = text.cellAt(x, 0); c && !c->transparent) {
            CHECK(doc->canvas().at(x, 0) == *c);
            ++covered;
        }
    REQUIRE(covered > 0);
    REQUIRE(doc->setActiveLayer(ids[1]));
    mergeLooksDifferent(w);
}

TEST_CASE("Merge Down of colours-only layers over a wide pair below is refused: the pair would change colour",
          "[layers][merge]") {
    MainWindow w;
    Document* doc = w.document();
    Layer base = background();
    base.cells.at(2, 1) = Cell{U'中', Color::indexed(Grey), Color::indexed(Blue)};
    base.cells.at(3, 1) = Cell{Glyph::continuation(), Color::indexed(Grey), Color::indexed(Blue)};
    Layer low = makeLayer(LayerKind::Cells, 8, 4, "Low");
    low.props.mode = LayerMode::ColoursOnly;
    low.cells.at(2, 1) = cell(U' ', White, Red);
    Layer high = makeLayer(LayerKind::Cells, 8, 4, "High");
    high.props.mode = LayerMode::ColoursOnly;
    SECTION("each layer colours one half") {
        high.cells.at(3, 1) = cell(U' ', Yellow, Green);
        load(w, {base, low, high});
        // the pair shows whole, in the colours laid last (the upper layer's)
        CHECK(doc->canvas().at(2, 1).bg == Color::indexed(Green));
        mergeLooksDifferent(w);
    }
    SECTION("the upper layer colours the same half as the lower one") {
        high.cells.at(2, 1) = cell(U' ', Yellow, Green);
        load(w, {base, low, high});
        mergeKeepsComposite(w);
    }
}

TEST_CASE("Merge Down of a styled pixel layer over cells that show a text layer below is refused",
          "[layers][merge]") {
    MainWindow w;
    Document* doc = w.document();
    Layer high = makeLayer(LayerKind::Pixels, 8, 4, "High");
    for (int x = 0; x < 4; ++x)
        high.cells.at(x, 0) = pixelLayerCell({LightCyan, Magenta});
    high.props.style = TextStyle{};
    high.props.style->effects = {Effect{true, PlateEffect{Blue, 1}}};
    REQUIRE(styledAtComposite(high.props));
    const std::vector<LayerId> ids =
        load(w, {makeTextLayer(hi(), "Words", 1, 0), makeLayer(LayerKind::Cells, 8, 4, "Low"), high});
    const Layer& text = *doc->layers().find(ids[0]);
    int covered = 0;
    for (int x = 0; x < 4; ++x)
        if (const Cell* c = text.cellAt(x, 0); c && !c->transparent) {
            CHECK(doc->canvas().at(x, 0) == *c);
            ++covered;
        }
    REQUIRE(covered > 0);
    mergeLooksDifferent(w);
}


TEST_CASE("Merge Down of a layer that isn't active keeps the active layer, one change each way", "[layers][merge]") {
    MainWindow w;
    Document* doc = w.document();
    const std::vector<LayerId> ids = load(w, {background(), letters("Low", 8, 4, 0, 0), letters("Top", 3, 2, 2, 1, true)});
    REQUIRE(doc->setActiveLayer(ids[1]));
    const std::vector<Layer> before = layersOf(doc);
    const Canvas shown = doc->canvas();
    UndoStack* undo = doc->undoStack();

    // the active layer's cells change under the tool where the composite
    // doesn't: activeCellsReplaced, once, and nothing else redrawn
    int replaced = 0;
    const auto conn = QObject::connect(doc, &Document::activeCellsReplaced, doc, [&] { ++replaced; });
    const auto once = [&](auto&& step) {
        Changes changes(doc);
        replaced = 0;
        step();
        CHECK(changes.layers == 1);
        CHECK(changes.cells == 0);
        CHECK(changes.active == 0);
        CHECK(replaced == 1);
        CHECK(doc->activeLayer() == ids[1]);
        CHECK(doc->layerCanvas() == layerCanvas(*doc->layers().find(ids[1]), 8, 4));
        CHECK(doc->canvas() == shown);
    };
    once([&] { REQUIRE(doc->mergeDown(ids[2])); });
    const std::vector<Layer> after = layersOf(doc);
    CHECK(after.size() == 2);
    for (int round = 0; round < 2; ++round) {
        once([&] { undo->undo(); });
        CHECK(layersOf(doc) == before);
        once([&] { undo->redo(); });
        CHECK(layersOf(doc) == after);
    }
    QObject::disconnect(conn);
}

namespace {

Layer solid(const std::string& name, int w, int h, int x, int y, char32_t ch) {
    Layer l = makeLayer(LayerKind::Cells, w, h, name, x, y);
    for (int cy = 0; cy < h; ++cy)
        for (int cx = 0; cx < w; ++cx)
            l.cells.at(cx, cy) = cell(ch, White, Blue);
    return l;
}

// A one-cell 'F' floating at (6, 0) under the Select tool, the layer
// `active` made active first.
void floatF(MainWindow& w, LayerId active) {
    act(w, "selectTool")->trigger();
    REQUIRE(w.document()->setActiveLayer(active));
    CellBlock b;
    b.width = b.height = 1;
    b.cells = {cell(U'F', White, Red)};
    REQUIRE(w.selectTool()->floatBlock(b, {6, 0}));
}

std::string row0(const Canvas& c) {
    std::string s;
    for (int x = 0; x < 8; ++x)
        s += c.at(x, 0).ch == U'F' ? 'F' : c.at(x, 0).ch == U'u' ? 'u' : c.at(x, 0).ch == U'l' ? 'l' : '.';
    return s;
}

} // namespace

TEST_CASE("Merge Down with a float on the upper layer lands it first and merges it", "[layers][merge][float]") {
    MainWindow w;
    Document* doc = w.document();
    const std::vector<LayerId> ids =
        load(w, {solid("bg", 8, 4, 0, 0, U'.'), solid("low", 8, 4, 0, 0, U'l'), solid("up", 3, 2, 5, 0, U'u')});
    floatF(w, ids[2]);
    UndoStack* undo = doc->undoStack();
    const int steps = undo->count();
    Changes changes(doc);
    REQUIRE(doc->mergeDown(ids[2]));
    CHECK(changes.layers == 1);
    CHECK(undo->count() == steps + 2); // the landing, then Merge Down
    CHECK(row0(doc->canvas()) == "llllluFu");
    const Layer merged = *doc->layers().find(ids[1]);
    CHECK(merged.cellAt(6, 0)->ch == U'F');
    undo->undo();
    CHECK(doc->layers().find(ids[2]));
    CHECK(doc->layers().find(ids[2])->cellAt(6, 0)->ch == U'F');
    CHECK(row0(doc->canvas()) == "llllluFu");
    undo->undo();
    CHECK(doc->layers().find(ids[2])->cellAt(6, 0)->ch == U'u');
    CHECK(row0(doc->canvas()) == "llllluuu");
}

TEST_CASE("Merge Down with a float on the lower layer keeps it in the merged layer", "[layers][merge][float]") {
    MainWindow w;
    Document* doc = w.document();
    const std::vector<LayerId> ids =
        load(w, {solid("bg", 8, 4, 0, 0, U'.'), solid("low", 8, 4, 0, 0, U'l'), solid("up", 3, 2, 5, 0, U'u')});
    // the float lands on the layer below the one merged, over cells 'up' covers
    floatF(w, ids[1]);
    UndoStack* undo = doc->undoStack();
    REQUIRE(doc->mergeDown(ids[2]));
    // 'up' lies above the landed F, so it shows; the F is still in the merged layer's cells
    CHECK(row0(doc->canvas()) == "llllluuu");
    undo->undo();
    CHECK(doc->layers().find(ids[1])->cellAt(6, 0)->ch == U'F');
    CHECK(doc->layers().find(ids[2]));
    undo->undo();
    CHECK(doc->layers().find(ids[1])->cellAt(6, 0)->ch == U'l');
}

TEST_CASE("Duplicate Layer with a float copies the landed cells", "[layers][duplicate][float]") {
    MainWindow w;
    Document* doc = w.document();
    const std::vector<LayerId> ids = load(w, {solid("bg", 8, 4, 0, 0, U'.'), solid("up", 3, 2, 5, 0, U'u')});
    floatF(w, ids[1]);
    UndoStack* undo = doc->undoStack();
    const int steps = undo->count();
    const LayerId copy = doc->duplicateLayer(ids[1]);
    REQUIRE(copy != 0);
    CHECK(undo->count() == steps + 2);
    CHECK(doc->layers().find(ids[1])->cellAt(6, 0)->ch == U'F');
    CHECK(doc->layers().find(copy)->cellAt(6, 0)->ch == U'F');
    CHECK(row0(doc->canvas()) == ".....uFu");
    undo->undo();
    CHECK_FALSE(doc->layers().find(copy));
    CHECK(doc->layers().find(ids[1])->cellAt(6, 0)->ch == U'F');
    undo->undo();
    CHECK(doc->layers().find(ids[1])->cellAt(6, 0)->ch == U'u');
}
