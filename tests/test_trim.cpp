// Trim in the core (PLAN §5, #610): trimBounds finds the smallest rectangle
// holding every cell that isn't blank, by the one rule the lint's
// blank-edge-rows check reads (irc::isEdgeBlank), and cropping to it moves
// every layer as Crop to Selection does.

#include "blockwright/ansi.h"
#include "blockwright/canvas_size.h"
#include "blockwright/composite.h"
#include "blockwright/irc.h"
#include "blockwright/lint_rules.h"
#include "util.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <vector>

using namespace bw;

namespace {

Cell letter(char32_t ch = U'A') {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(LightRed);
    return c;
}

} // namespace

TEST_CASE("trimBounds keeps an underlined space and a coloured space as art", "[trim]") {
    Canvas c(8, 5);
    c.at(2, 1).attrs = attr::Underline;  // the line shows
    CHECK(trimBounds(c) == CellRect{2, 1, 1, 1});
    c.at(6, 3).bg = Color::indexed(Blue);
    CHECK(trimBounds(c) == CellRect{2, 1, 5, 3});

    // a margin of spaces on blue is a margin the artist drew: nothing goes
    Canvas framed(8, 5);
    for (int y = 0; y < 5; ++y)
        for (int x = 0; x < 8; ++x)
            framed.at(x, y).bg = Color::indexed(Blue);
    framed.at(4, 2) = letter();
    CHECK(trimBounds(framed) == CellRect{0, 0, 8, 5});
}

TEST_CASE("a trim cuts the canvas-sized layers and moves every other layer's offset", "[trim]") {
    LayerStack stack(12, 8);
    Layer bottom = makeLayer(LayerKind::Cells, 12, 8, "Background");
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 12; ++x)
            bottom.cells.at(x, y) = Cell{};
    for (int y = 2; y < 6; ++y)
        for (int x = 3; x < 9; ++x)
            bottom.cells.at(x, y) = letter();
    stack.add(std::move(bottom));
    Layer small = makeLayer(LayerKind::Cells, 2, 2, "Small", 5, 3);
    small.cells.at(0, 0) = letter(U'S');
    stack.add(std::move(small));
    Layer ref = makeLayer(LayerKind::Reference, 0, 0, "Ref");
    ref.props.reference = ReferenceImage{nullptr, 40, 50, 16, 16, 50};
    stack.add(std::move(ref));

    const std::optional<CellRect> rect = trimBounds(composite(stack, {}));
    REQUIRE(rect);
    CHECK(*rect == CellRect{3, 2, 6, 4});
    const LayerStack next = cropCanvas(stack, *rect, 8);
    CHECK(next.width() == 6);
    CHECK(next.height() == 4);
    REQUIRE(next.size() == 3);
    CHECK(next[0].bounds() == CellRect{0, 0, 6, 4});
    CHECK(next[1].bounds() == CellRect{2, 1, 2, 2});
    CHECK(next[1].cells == stack[1].cells);
    REQUIRE(next[2].props.reference);
    CHECK(next[2].props.reference->x == 40 - 3 * 8);
    CHECK(next[2].props.reference->y == 50 - 2 * 16);
    CHECK(composite(next, {}).at(2, 1).ch == Glyph(U'S'));
}
