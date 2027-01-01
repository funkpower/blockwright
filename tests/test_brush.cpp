// Ramps, the shading ladder, the common brush machinery (footprints,
// strokes, masks, pressure, preview and the one-delta-per-stroke edit) and
// the ramp shade brush.

#include "blockwright/ansi.h"
#include "blockwright/brush.h"
#include "blockwright/brushes/shading.h"
#include "blockwright/ramp.h"
#include "util.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <climits>
#include <cstdlib>
#include <random>
#include <set>
#include <string>

using namespace bw;

namespace {

Ramp steel() { return *findRamp("steel"); }  // k K w W

// A dark solid as it is written: a space on the colour, fg black.
Cell solid(std::uint8_t c) {
    Cell cell;
    cell.ch = U' ';
    cell.fg = Color::indexed(Black);
    cell.bg = Color::indexed(c);
    return cell;
}

Cell shade(char32_t g, std::uint8_t fg, std::uint8_t bg) {
    Cell cell;
    cell.ch = g;
    cell.fg = Color::indexed(fg);
    cell.bg = Color::indexed(bg);
    return cell;
}

Canvas filled(int w, int h, const Cell& c) {
    Canvas canvas(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            canvas.at(x, y) = c;
    return canvas;
}

std::set<std::pair<int, int>> cellsOf(const CellEdit& e) {
    std::set<std::pair<int, int>> s;
    for (const auto& c : e.changes)
        s.insert({c.x, c.y});
    return s;
}

} // namespace

TEST_CASE("selection masks and the transparent lock", "[brush]") {
    Canvas c = filled(8, 3, solid(Black));
    c.at(2, 1).transparent = true;
    const RampShadeBrush up(steel(), ShadeDirection::Lighten);
    const std::vector<Dab> row = {{0, 1}, {7, 1}};

    CHECK(paintStroke(c, up, {}, row).changes.size() == 8);  // no lock: a transparent cell is painted

    StrokeOptions locked;
    locked.lockTransparent = true;
    const CellEdit e = paintStroke(c, up, {}, row, locked);
    CHECK(e.changes.size() == 7);
    CHECK_FALSE(cellsOf(e).count({2, 1}));

    StrokeOptions sel;
    sel.selection = std::make_shared<const Mask>(Mask::rect(8, 3, 5, 0, 3, 2));  // corners in any order
    CHECK(cellsOf(paintStroke(c, up, {}, row, sel)) == std::set<std::pair<int, int>>{{3, 1}, {4, 1}, {5, 1}});
    CHECK(paintRegion(c, up, {}, sel).changes.size() == 9);

    // A mask clips to its canvas, and a mask smaller than the canvas
    // selects nothing beyond it.
    const Mask m = Mask::rect(8, 3, -5, -5, 1, 0);
    CHECK(m.contains(0, 0));
    CHECK(m.contains(1, 0));
    CHECK_FALSE(m.contains(-1, 0));
    CHECK_FALSE(m.contains(0, 1));
    StrokeOptions small;
    small.selection = std::make_shared<const Mask>(4, 3, true);
    CHECK(paintRegion(c, up, {}, small).changes.size() == 12);
}

TEST_CASE("a stroke previews live and commits as one delta", "[brush]") {
    Canvas c = filled(12, 6, solid(Grey));
    c.at(3, 2) = shade(U'x', White, Black);  // text is left alone
    const Canvas original = c;
    const RampShadeBrush down(steel(), ShadeDirection::Darken);
    BrushSettings s;
    s.size = 3;
    Stroke stroke(c, down, s);
    CHECK(stroke.edit().empty());
    CHECK(stroke.preview() == c);

    stroke.addDab({2, 2});
    const Canvas mid = stroke.preview();
    CHECK(rungOf(steel(), mid.at(2, 2)) == 7);
    CHECK(mid.at(6, 2) == c.at(6, 2));
    CHECK(c == original);  // the canvas is untouched until the edit is applied

    stroke.addDab({8, 3});
    const CellEdit e = stroke.edit();
    // row-major, each cell once
    for (size_t i = 1; i < e.changes.size(); ++i)
        CHECK(std::make_pair(e.changes[i - 1].y, e.changes[i - 1].x) < std::make_pair(e.changes[i].y, e.changes[i].x));
    CHECK_FALSE(cellsOf(e).count({3, 2}));

    Canvas applied = c;
    e.apply(applied);
    CHECK(applied == stroke.preview());
    e.revert(applied);
    CHECK(applied == original);

    // A cell painted back to its own value isn't in the delta.
    Stroke same(c, down, s);
    same.set(0, 0, c.at(0, 0));
    CHECK(same.painted(0, 0));
    CHECK(same.edit().empty());
    CHECK_FALSE(same.set(-1, 0, Cell{}));
    CHECK_FALSE(same.cellAt(12, 0));
    CHECK_FALSE(same.originalAt(0, -1));
}
