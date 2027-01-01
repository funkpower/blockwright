// Canvas Size in the core (PLAN §5, #397): the shift each anchor gives, what
// happens to each kind of layer, the blank cells, wide pairs cut at the new
// edges, and the limits.

#include "blockwright/ansi.h"
#include "blockwright/canvas_size.h"
#include "blockwright/composite.h"
#include "blockwright/project.h"
#include "util.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>

using namespace bw;

namespace {

constexpr Anchor kAnchors[] = {Anchor::TopLeft,    Anchor::Top,    Anchor::TopRight,
                               Anchor::Left,       Anchor::Centre, Anchor::Right,
                               Anchor::BottomLeft, Anchor::Bottom, Anchor::BottomRight};

// A cell nothing else on these canvases holds: its letter is its place.
Cell mark(int x, int y) {
    Cell c;
    c.ch = char32_t(U'A' + (x + 7 * y) % 26);
    c.fg = Color::indexed(std::uint8_t(1 + (x + y) % 15));
    c.bg = Color::indexed(std::uint8_t((x * 3 + y) % 8));
    return c;
}

Layer marked(LayerKind kind, int w, int h, std::string name, int x = 0, int y = 0) {
    Layer l = makeLayer(kind, w, h, std::move(name), x, y);
    for (int cy = 0; cy < h; ++cy)
        for (int cx = 0; cx < w; ++cx)
            l.cells.at(cx, cy) = mark(cx, cy);
    return l;
}

// A canvas-sized marked background on a w by h stack.
LayerStack background(int w, int h) {
    LayerStack s(w, h);
    s.add(marked(LayerKind::Cells, w, h, "Background"));
    return s;
}

// Every cell of `next` at (x, y) is `old`'s at (x - dx, y - dy) where that is
// on `old`, and `blank` where it isn't.
void checkMoved(const Canvas& old, const Canvas& next, CellShift s, const Cell& blank) {
    for (int y = 0; y < next.height(); ++y)
        for (int x = 0; x < next.width(); ++x) {
            const int sx = x - s.dx, sy = y - s.dy;
            INFO("cell " << x << "," << y);
            if (old.contains(sx, sy))
                CHECK(next.at(x, y) == old.at(sx, sy));
            else
                CHECK(next.at(x, y) == blank);
        }
}

} // namespace

TEST_CASE("the background follows the canvas at every anchor, growing and shrinking") {
    const LayerStack old = background(10, 6);
    for (Anchor a : kAnchors)
        for (auto [w, h] : {std::pair{15, 9}, std::pair{7, 4}, std::pair{13, 3}, std::pair{4, 8}}) {
            INFO("anchor " << anchorName(a) << " to " << w << "x" << h);
            const CellShift s = anchorShift(10, 6, w, h, a);
            const LayerStack next = resizeCanvas(old, w, h, s, 8);
            REQUIRE(next.width() == w);
            REQUIRE(next.height() == h);
            REQUIRE(next.size() == 1);
            const Layer& l = next[0];
            CHECK(l.bounds() == CellRect{0, 0, w, h});
            CHECK(l.props.id == old[0].props.id);
            CHECK(l.props.name == "Background");
            // the bottom cells layer gains the blank the document gives
            // there: a space, grey on black, opaque
            checkMoved(old[0].cells, l.cells, s, Cell{});
            // and the canvas shows the same
            CHECK(composite(next) == l.cells);
        }
}

TEST_CASE("text, generator, smaller, moved and larger layers keep all their cells and move") {
    LayerStack old = background(10, 6);
    const Layer small = marked(LayerKind::Cells, 3, 2, "Small", 4, 2);
    const Layer moved = marked(LayerKind::Cells, 10, 6, "Moved", 1, 0);
    const Layer large = marked(LayerKind::Pixels, 14, 9, "Large", -2, -1);
    const Layer text = marked(LayerKind::Text, 5, 1, "Text", 2, 5);
    const Layer generator = marked(LayerKind::Generator, 10, 6, "Generator");
    for (const Layer& l : {small, moved, large, text, generator})
        old.add(l);

    for (Anchor a : kAnchors)
        for (auto [w, h] : {std::pair{16, 8}, std::pair{4, 3}}) {
            INFO("anchor " << anchorName(a) << " to " << w << "x" << h);
            const CellShift s = anchorShift(10, 6, w, h, a);
            const LayerStack next = resizeCanvas(old, w, h, s, 8);
            REQUIRE(next.size() == old.size());
            CHECK(next.nextId() == old.nextId());
            for (std::size_t i = 1; i < old.size(); ++i) {
                INFO("layer " << old[i].props.name);
                Layer expect = old[i];
                expect.props.x += s.dx;
                expect.props.y += s.dy;
                CHECK(next[i] == expect);
            }
        }
}

TEST_CASE("growing then shrinking back gives the stack back, at every anchor") {
    LayerStack old = background(9, 5);
    old.add(marked(LayerKind::Cells, 3, 3, "Small", 2, 1));
    Layer ref = makeLayer(LayerKind::Reference, 0, 0, "Sketch");
    ref.props.reference = ReferenceImage{std::make_shared<const std::string>("x"), 0, 0, 10, 10, 50};
    old.add(ref);
    for (Anchor a : kAnchors) {
        INFO("anchor " << anchorName(a));
        const LayerStack grown = resizeCanvas(old, 14, 8, anchorShift(9, 5, 14, 8, a), 9);
        const LayerStack back = resizeCanvas(grown, 9, 5, anchorShift(14, 8, 9, 5, a), 9);
        CHECK(back == old);
    }
}

TEST_CASE("cropCanvas cuts a canvas-sized layer and only moves every other (#609)", "[crop]") {
    LayerStack old = background(10, 6);
    old.add(marked(LayerKind::Cells, 4, 3, "Small", 5, 2));
    old.add(marked(LayerKind::Pixels, 10, 6, "Pixels"));
    const CellRect rect{3, 1, 5, 3};
    const LayerStack next = cropCanvas(old, rect, 8);

    CHECK(next.width() == 5);
    CHECK(next.height() == 3);
    REQUIRE(next.size() == 3);
    // canvas-sized layers are the new canvas, holding the rectangle's cells
    for (const std::size_t i : {std::size_t(0), std::size_t(2)}) {
        CHECK(next[i].bounds() == CellRect{0, 0, 5, 3});
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 5; ++x)
                CHECK(next[i].cells.at(x, y) == old[i].cells.at(x + 3, y + 1));
    }
    // the smaller layer keeps every cell and moves by the shift
    CHECK(next[1].bounds() == CellRect{2, 1, 4, 3});
    CHECK(next[1].cells == old[1].cells);
    CHECK(next == resizeCanvas(old, 5, 3, {-3, -1}, 8));
}
