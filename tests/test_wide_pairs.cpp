// Wide pairs (PLAN §16, slice 2): a wide glyph's lead and the continuation
// right of it are one thing to every edit, transform and the compositor.
// Each path has a test with a pair and one with a lone wide cell, a wide
// glyph with no continuation, which is an ordinary glyph to every rule.
// The tests build pairs with Glyph::continuation().

#include "blockwright/brush.h"
#include "blockwright/brushes/drawing.h"
#include "blockwright/composite.h"
#include "blockwright/edit.h"
#include "blockwright/glyph.h"
#include "blockwright/halfblock.h"
#include "blockwright/layer.h"
#include "blockwright/selection.h"
#include "blockwright/style_draw.h"
#include "blockwright/text_style.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace bw;

namespace {

const Glyph kCont = Glyph::continuation();

Cell cell(Glyph g, std::uint8_t fg, std::uint8_t bg) {
    Cell c;
    c.ch = g;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    return c;
}

// A canvas of `w` by `h` spaces, grey on black.
Canvas blank(int w, int h = 1) { return Canvas(w, h); }

// Puts 中 at (x, y) and its continuation at (x + 1, y), both fg on bg.
void putPair(Canvas& c, int x, int y, std::uint8_t fg = Yellow, std::uint8_t bg = Blue) {
    c.at(x, y) = cell(U'中', fg, bg);
    c.at(x + 1, y) = cell(kCont, fg, bg);
}

// One change of `c`'s cell (x, y) to `after`.
CellEdit change(const Canvas& c, int x, int y, const Cell& after) {
    CellEdit e;
    e.changes.push_back({x, y, c.at(x, y), after});
    return e;
}

Canvas applied(Canvas c, const CellEdit& e) {
    e.apply(c);
    return c;
}

// The canvas with the edit settled (settleWide) and applied.
Canvas settled(const Canvas& c, const CellEdit& e) { return applied(c, settleWide(c, e)); }

std::string glyphs(const Canvas& c, int y = 0) {
    std::string s;
    for (int x = 0; x < c.width(); ++x) {
        const Glyph g = c.at(x, y).ch;
        if (g.isContinuation())
            s += '+';
        else if (g == Glyph(U'中'))
            s += 'W';
        else if (const auto cp = g.codePoint(); cp && *cp < 0x80)
            s += char(*cp);
        else
            s += '?';
    }
    return s;
}

bool sameColours(const Cell& a, const Cell& b) { return a.fg == b.fg && a.bg == b.bg && a.attrs == b.attrs; }

// Every continuation has a lead on its left, in the lead's colours.
bool pairsWhole(const Canvas& c) {
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x)
            if (c.at(x, y).ch.isContinuation()) {
                if (x == 0 || c.at(x - 1, y).ch.isContinuation())
                    return false;
                if (!sameColours(c.at(x - 1, y), c.at(x, y)))
                    return false;
            }
    return true;
}

LayerStack twoLayers(int w, int h = 1) {
    LayerStack s(w, h);
    s.add(makeLayer(LayerKind::Cells, w, h, "bottom"));
    s.add(makeLayer(LayerKind::Cells, w, h, "top"));
    // the top layer starts clear
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            const_cast<Layer&>(s.layers()[1]).cells.at(x, y) = transparentCell();
    return s;
}

Layer& layer(LayerStack& s, std::size_t i) { return const_cast<Layer&>(s.layers()[i]); }

} // namespace

TEST_CASE("settleWide: overwriting a pair's lead leaves its continuation a space in the pair's colours", "[wide][settle]") {
    Canvas c = blank(6);
    putPair(c, 2, 0, Yellow, Blue);
    const Canvas out = settled(c, change(c, 2, 0, cell(U'A', White, Red)));
    CHECK(glyphs(out) == "  A   ");
    CHECK(out.at(3, 0).fg == Color::indexed(Yellow));
    CHECK(out.at(3, 0).bg == Color::indexed(Blue));
}

TEST_CASE("settleWide: overwriting a pair's continuation leaves its lead a space in the pair's colours", "[wide][settle]") {
    Canvas c = blank(6);
    putPair(c, 2, 0, Yellow, Blue);
    const Canvas out = settled(c, change(c, 3, 0, cell(U'B', White, Red)));
    CHECK(glyphs(out) == "   B  ");
    CHECK(out.at(2, 0).fg == Color::indexed(Yellow));
    CHECK(out.at(2, 0).bg == Color::indexed(Blue));
}

TEST_CASE("settleWide keeps an edit's own flags and undoes exactly", "[wide][settle]") {
    Canvas c = blank(6);
    putPair(c, 2, 0);
    CellEdit e = change(c, 2, 0, cell(U'A', White, Red));
    e.moves = true;
    const CellEdit s = settleWide(c, e);
    CHECK(s.moves);
    Canvas out = applied(c, s);
    s.revert(out);
    CHECK(out == c);
}

namespace {

CellBlock pairBlock() {
    CellBlock b(3, 1);
    b.at(0, 0) = cell(U'中', Yellow, Blue);
    b.at(1, 0) = cell(kCont, Yellow, Blue);
    b.at(2, 0) = cell(U'A', White, Red);
    return b;
}

} // namespace

TEST_CASE("a move keeps a pair whole, and clips it at the edge as a paste does", "[wide][move]") {
    Canvas c = blank(8);
    putPair(c, 1, 0, Yellow, Blue);
    SECTION("inside the canvas") {
        const SelectionEdit r = moveSelection(c, Selection({1, 0, 2, 1}), 3, 0);
        CHECK(glyphs(applied(c, r.edit)) == "    W+  ");
    }
    SECTION("to the right edge") {
        const SelectionEdit r = moveSelection(c, Selection({1, 0, 2, 1}), 6, 0);
        const Canvas out = applied(c, r.edit);
        CHECK(glyphs(out) == "        ");
        CHECK(out.at(7, 0).bg == Color::indexed(Blue));
    }
    SECTION("half the pair selected") {
        const SelectionEdit r = moveSelection(c, Selection({2, 0, 1, 1}), 3, 0);
        const Canvas out = settled(c, r.edit);
        CHECK(glyphs(out) == "        ");
        CHECK(out.at(5, 0).bg == Color::indexed(Blue));
        CHECK(out.at(1, 0).bg == Color::indexed(Blue));
    }
}

TEST_CASE("a horizontal flip keeps a pair's lead on the left", "[wide][flip]") {
    SECTION("transformed") {
        const CellBlock b = transformed(pairBlock(), Transform::FlipHorizontal);
        CHECK(b.at(0, 0).ch == Glyph(U'A'));
        CHECK(b.at(1, 0).ch == Glyph(U'中'));
        CHECK(b.at(2, 0).ch.isContinuation());
    }
    SECTION("in place") {
        Canvas c = blank(6);
        putPair(c, 1, 0);
        c.at(3, 0) = cell(U'/', White, Red);
        const SelectionEdit r = transformSelection(c, Selection({0, 0, 4, 1}), Transform::FlipHorizontal);
        const Canvas out = applied(c, r.edit);
        CHECK(glyphs(out) == "\\W+   ");
        CHECK(pairsWhole(out));
    }
    SECTION("flipped twice is the block again") {
        CHECK(transformed(transformed(pairBlock(), Transform::FlipHorizontal), Transform::FlipHorizontal) ==
              pairBlock());
    }
}

TEST_CASE("rotation refuses a selection that holds either half of a pair, all or nothing", "[wide][rotate]") {
    Canvas c = blank(6, 4);
    putPair(c, 2, 1);
    c.at(0, 0) = cell(U'A', White, Red);
    for (const Transform t : {Transform::RotateClockwise, Transform::RotateCounterClockwise})
        for (const CellRect r : {CellRect{0, 0, 4, 3}, CellRect{0, 0, 3, 3}, CellRect{3, 0, 2, 3}}) {
            INFO("rect " << r.x << "," << r.y << " " << r.width << "x" << r.height);
            const Selection sel(r);
            CHECK(selectionHoldsPair(c, sel));
            const SelectionEdit e = transformSelection(c, sel, t);
            CHECK(e.edit.empty());
            CHECK(e.selection == sel);
        }
    CHECK(blockHoldsPair(pairBlock()));
    CHECK_FALSE(selectionHoldsPair(c, Selection({0, 0, 2, 4})));
}

TEST_CASE("composite: a pair shows only where both halves show", "[wide][composite]") {
    LayerStack s = twoLayers(6);
    putPair(layer(s, 0).cells, 2, 0, Yellow, Blue);
    SECTION("nothing over it") {
        const Canvas out = composite(s);
        CHECK(glyphs(out) == "  W+  ");
    }
    SECTION("its continuation covered") {
        layer(s, 1).cells.at(3, 0) = cell(U'X', White, Red);
        const Canvas out = composite(s);
        CHECK(glyphs(out) == "   X  ");
        CHECK(out.at(2, 0).fg == Color::indexed(Yellow));
        CHECK(out.at(2, 0).bg == Color::indexed(Blue));
    }
    SECTION("its lead covered") {
        layer(s, 1).cells.at(2, 0) = cell(U'X', White, Red);
        const Canvas out = composite(s);
        CHECK(glyphs(out) == "  X   ");
        CHECK(out.at(3, 0).bg == Color::indexed(Blue));
    }
    SECTION("a chars-only layer over one half") {
        layer(s, 1).props.mode = LayerMode::CharsOnly;
        layer(s, 1).cells.at(3, 0) = cell(U'X', White, Red);
        const Canvas out = composite(s);
        CHECK(glyphs(out) == "   X  ");
        CHECK(out.at(3, 0).bg == Color::indexed(Blue));
    }
    SECTION("another pair over it, a cell to the right") {
        putPair(layer(s, 1).cells, 3, 0, White, Red);
        const Canvas out = composite(s);
        CHECK(glyphs(out) == "   W+ ");
        CHECK(out.at(2, 0).bg == Color::indexed(Blue));
        CHECK(pairsWhole(out));
    }
    SECTION("its lead on the last column, its continuation off the canvas") {
        LayerStack t(4, 1);
        Layer wide = makeLayer(LayerKind::Cells, 6, 1);
        putPair(wide.cells, 3, 0, Yellow, Blue);
        t.add(std::move(wide));
        const Canvas out = composite(t);
        CHECK(glyphs(out) == "    ");
        CHECK(out.at(3, 0).bg == Color::indexed(Blue));
    }
}
