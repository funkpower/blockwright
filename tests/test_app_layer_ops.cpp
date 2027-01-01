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
