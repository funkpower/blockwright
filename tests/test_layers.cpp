// Layer model: kinds, properties, the stack, pixel layer cells and edits
// (PLAN §5).

#include "blockwright/layer.h"
#include "blockwright/ansi.h"
#include "blockwright/brush.h"
#include "blockwright/brushes/drawing.h"
#include "blockwright/edit.h"
#include "blockwright/halfblock.h"
#include "blockwright/ramp.h"
#include "blockwright/selection.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <climits>

using namespace bw;

TEST_CASE("ids from a file are kept, and new ids go above them", "[layers]") {
    LayerStack s(4, 4);
    Layer l = makeLayer(LayerKind::Cells, 4, 4);
    l.props.id = 7;
    CHECK(s.add(l) == 7);
    CHECK_THROWS_AS(s.add(l), LayerError);
    CHECK(s.size() == 1);
    CHECK(s.add(makeLayer(LayerKind::Cells, 1, 1)) == 8);
    Layer low = makeLayer(LayerKind::Cells, 1, 1);
    low.props.id = 3;
    CHECK(s.add(low) == 3);
    CHECK(s.nextId() == 9);
    // the last id there is leaves none to give
    Layer last = makeLayer(LayerKind::Cells, 1, 1);
    last.props.id = UINT32_MAX;
    CHECK(s.add(last) == UINT32_MAX);
    CHECK_THROWS_AS(s.add(makeLayer(LayerKind::Cells, 1, 1)), LayerError);
}

TEST_CASE("bake turns a text layer into cells, keeping everything else", "[layers]") {
    Layer t = makeLayer(LayerKind::Text, 3, 1, "title", 4, 5);
    t.cells.at(0, 0) = Cell{U'H', Color::indexed(White), Color::indexed(Blue), 0, false};
    t.props.id = 9;
    t.props.mode = LayerMode::CharsOnly;
    const Layer b = bake(t);
    CHECK(b.props.kind == LayerKind::Cells);
    LayerProperties want = t.props;
    want.kind = LayerKind::Cells;
    CHECK(b.props == want);
    CHECK(b.cells == t.cells);
    const Layer p = makeLayer(LayerKind::Pixels, 2, 2);
    CHECK(bake(p) == p);
}

TEST_CASE("bake turns a generator layer's cached cells into a cells layer", "[layers][generator]") {
    Layer g = makeLayer(LayerKind::Generator, 2, 1, "stars", -1, 2);
    g.cells.at(1, 0) = Cell{U'*', Color::indexed(Yellow), Color::indexed(Black), 0, false};
    g.props.id = 4;
    g.props.alphaLocked = true;
    const Layer b = bake(g);
    LayerProperties want = g.props;
    want.kind = LayerKind::Cells;
    CHECK(b.props == want);
    CHECK(b.cells == g.cells);
    CHECK(b.cells.at(0, 0).transparent);
}

TEST_CASE("a layer edit's before is the layer's cell, so undo restores it", "[layers]") {
    // a tool builds its edit against the composite it shows: the layer's
    // transparent cell shows the background's ░ there
    Layer l = makeLayer(LayerKind::Cells, 2, 1, "", 1, 0);
    const Layer original = l;
    const Cell shownThere{kShadeLight, Color::indexed(White), Color::indexed(Blue), 0, false};
    const Cell a{U'A', Color::indexed(White), Color::indexed(Black), 0, false};
    CellEdit canvasEdit;
    canvasEdit.changes = {{1, 0, shownThere, a}, {2, 0, shownThere, transparentCell()}};
    const CellEdit e = toLayerEdit(l, canvasEdit);
    // the second change leaves the layer's cell as it is: dropped
    REQUIRE(e.changes.size() == 1);
    CHECK(e.changes[0].before == transparentCell());
    e.apply(l.cells);
    CHECK(l.cells.at(0, 0) == a);
    e.revert(l.cells);
    CHECK(l == original);
    CHECK(l.cells.at(0, 0).transparent);
}

namespace {

Cell glyphCell(char32_t ch, std::uint8_t fg = White, std::uint8_t bg = Black) {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    return c;
}

} // namespace

TEST_CASE("an alpha-locked layer keeps every edit off its transparency", "[layers][pixels]") {
    Layer l = makeLayer(LayerKind::Cells, 3, 1);
    l.cells.at(0, 0) = glyphCell(U'a');
    l.props.alphaLocked = true;
    const auto e = fitLayerEdit(l, CellEdit{{{0, 0, Cell{}, transparentCell()},
                                             {1, 0, Cell{}, glyphCell(U'b')},
                                             {2, 0, Cell{}, setLayerPixel(transparentCell(), false, Red)}}});
    REQUIRE(e);
    CHECK(e->empty());
    // opaque over opaque goes through
    const auto recolour = fitLayerEdit(l, CellEdit{{{0, 0, Cell{}, glyphCell(U'a', Red)}}});
    REQUIRE(recolour);
    REQUIRE(recolour->changes.size() == 1);
    CHECK(recolour->changes[0].after == glyphCell(U'a', Red));

    // a pixel layer: per pixel
    Layer px = makeLayer(LayerKind::Pixels, 2, 1);
    px.cells.at(0, 0) = pixelLayerCell({Blue, std::nullopt});
    px.props.alphaLocked = true;
    const auto p = fitLayerEdit(px, CellEdit{{{0, 0, Cell{}, pixelLayerCell({Red, std::nullopt})},
                                              {1, 0, Cell{}, pixelLayerCell({Red, std::nullopt})}}});
    REQUIRE(p);
    REQUIRE(p->changes.size() == 1);  // the set pixel repainted, the clear cell left
    CHECK(layerPixels(p->changes[0].after) == LayerPixels{Red, std::nullopt});
    const auto both = fitLayerEdit(px, CellEdit{{{0, 0, Cell{}, pixelLayerCell({Red, Red})}}});
    REQUIRE(both);
    CHECK(both->empty());
    const auto clear = fitLayerEdit(px, CellEdit{{{0, 0, Cell{}, transparentCell()}}});
    REQUIRE(clear);
    CHECK(clear->empty());
}

TEST_CASE("under the alpha lock a move that would clear a cell is refused whole", "[layers][selection]") {
    // b c . moved one right: b lifted (cleared), b onto c, c onto the clear cell
    Layer l = makeLayer(LayerKind::Cells, 3, 1);
    l.cells.at(0, 0) = glyphCell(U'b');
    l.cells.at(1, 0) = glyphCell(U'c');
    l.props.alphaLocked = true;
    CellEdit move{{{0, 0, Cell{}, transparentCell()}, {1, 0, Cell{}, glyphCell(U'b')}, {2, 0, Cell{}, glyphCell(U'c')}}};
    move.moves = true;
    CHECK_FALSE(fitLayerEdit(l, move));
    // the same changes not as a move: each kept or dropped on its own
    move.moves = false;
    const auto apart = fitLayerEdit(l, move);
    REQUIRE(apart);
    REQUIRE(apart->changes.size() == 1);
    CHECK(apart->changes[0].after == glyphCell(U'b'));
    // a paste (a move that clears nothing) lands on the opaque cells
    CellEdit paste{{{1, 0, Cell{}, glyphCell(U'x')}, {2, 0, Cell{}, glyphCell(U'y')}}};
    paste.moves = true;
    const auto pasted = fitLayerEdit(l, paste);
    REQUIRE(pasted);
    REQUIRE(pasted->changes.size() == 1);
    CHECK(pasted->changes[0].x == 1);
    // unlocked the move goes through
    l.props.alphaLocked = false;
    move.moves = true;
    const auto free = fitLayerEdit(l, move);
    REQUIRE(free);
    CHECK(free->changes.size() == 3);

    // a pixel layer: a move that clears a set pixel
    Layer px = makeLayer(LayerKind::Pixels, 2, 1);
    px.cells.at(0, 0) = pixelLayerCell({Blue, Blue});
    px.cells.at(1, 0) = pixelLayerCell({Red, std::nullopt});
    px.props.alphaLocked = true;
    CellEdit shift{{{0, 0, Cell{}, pixelLayerCell({std::nullopt, Blue})}, {1, 0, Cell{}, pixelLayerCell({Blue, std::nullopt})}}};
    shift.moves = true;
    CHECK_FALSE(fitLayerEdit(px, shift));
}
