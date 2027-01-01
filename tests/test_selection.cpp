// Selections, paste modes, flips, rotations, glyph remaps and mirror mode.

#include "blockwright/selection.h"

#include "blockwright/cp437.h"
#include "blockwright/layer.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace bw;

namespace {

Cell glyph(char32_t ch, std::uint8_t fg = Grey, std::uint8_t bg = Black) {
    return Cell{ch, Color::indexed(fg), Color::indexed(bg), 0, false};
}

// A canvas whose row y holds `rows[y]`, grey on blue so no cell is blank.
Canvas canvasOf(const std::vector<std::u32string>& rows) {
    Canvas cv(static_cast<int>(rows[0].size()), static_cast<int>(rows.size()));
    for (int y = 0; y < cv.height(); ++y)
        for (int x = 0; x < cv.width(); ++x)
            cv.at(x, y) = glyph(rows[y][x], Grey, Blue);
    return cv;
}

std::u32string row(const Canvas& cv, int y) {
    std::u32string s;
    for (int x = 0; x < cv.width(); ++x)
        s += cv.at(x, y).ch.codePoint().value();
    return s;
}

Canvas applied(Canvas cv, const CellEdit& e) {
    e.apply(cv);
    return cv;
}

// Each change once, before = the canvas, after != before.
void checkWellFormed(const Canvas& cv, const CellEdit& e) {
    for (size_t i = 0; i < e.changes.size(); ++i) {
        const CellChange& c = e.changes[i];
        REQUIRE(cv.contains(c.x, c.y));
        CHECK(c.before == cv.at(c.x, c.y));
        CHECK_FALSE(identical(c.before, c.after));
        for (size_t j = i + 1; j < e.changes.size(); ++j)
            CHECK_FALSE((e.changes[j].x == c.x && e.changes[j].y == c.y));
    }
}

} // namespace

TEST_CASE("cut is copy plus a clear, and the clear is one edit") {
    const Canvas cv = canvasOf({U"abcd", U"efgh"});
    const Selection sel(CellRect{1, 0, 2, 2});
    const CellEdit e = clearSelection(cv, sel);
    checkWellFormed(cv, e);
    CHECK(e.changes.size() == 4);
    const Canvas out = applied(cv, e);
    CHECK(row(out, 0) == U"a  d");
    CHECK(out.at(1, 0) == Cell{});
    Canvas back = out;
    e.revert(back);
    CHECK(back == cv);
    // clearing blank cells changes nothing
    CHECK(clearSelection(out, sel).empty());
}

TEST_CASE("paste normal writes every cell and drops what falls off the canvas") {
    const Canvas cv = canvasOf({U"....", U"....", U"...."});
    CellBlock b(2, 2);
    b.at(0, 0) = glyph(U'A');
    b.at(1, 0) = Cell{};  // blank: normal mode writes it
    b.at(0, 1) = glyph(U'C');
    b.at(1, 1) = glyph(U'D');

    const CellEdit e = pasteBlock(cv, b, 1, 1, PasteMode::Normal);
    checkWellFormed(cv, e);
    const Canvas out = applied(cv, e);
    CHECK(row(out, 1) == U".A .");
    CHECK(row(out, 2) == U".CD.");

    // off the right and bottom edges
    CHECK(row(applied(cv, pasteBlock(cv, b, 3, 2, PasteMode::Normal)), 2) == U"...A");
    // off the top-left
    const Canvas tl = applied(cv, pasteBlock(cv, b, -1, -1, PasteMode::Normal));
    CHECK(row(tl, 0) == U"D...");
    // entirely off
    CHECK(pasteBlock(cv, b, 4, 0, PasteMode::Normal).empty());
    CHECK(pasteBlock(cv, b, -2, 0, PasteMode::Normal).empty());
    CHECK(pasteBlock(cv, b, 2147483600, 2147483600, PasteMode::Normal).empty());
    CHECK(pasteBlock(cv, CellBlock{}, 0, 0, PasteMode::Normal).empty());
}

TEST_CASE("paste transparent skips the block's blank cells") {
    const Canvas cv = canvasOf({U"xxxx"});
    CellBlock b(4, 1);
    b.at(0, 0) = glyph(U'A');
    b.at(1, 0) = Cell{};                     // space on black: skipped
    b.at(2, 0) = glyph(U' ', Grey, Red);     // space on red: written
    b.at(3, 0) = glyph(U'\0');               // NUL on black: skipped
    const Canvas out = applied(cv, pasteBlock(cv, b, 0, 0, PasteMode::Transparent));
    CHECK(row(out, 0) == U"Ax x");
    CHECK(out.at(1, 0) == cv.at(1, 0));
    CHECK(out.at(2, 0).bg == Color::indexed(Red));
}

TEST_CASE("every glyph remap is closed and undoes itself") {
    // all 40 CP437 box glyphs, the half blocks and the paired glyphs
    const std::u32string glyphs =
        U"│┤╡╢╖╕╣║╗╝╜╛┐└┴┬├─┼╞╟╚╔╩╦╠═╬╧╨╤╥╙╘╒╓╫╪┘┌▀▄▌▐/\\()[]{}<>≤≥►◄▲▼→←↑↓⌐¬-|↔↕░A ";
    for (const char32_t ch : glyphs) {
        INFO(static_cast<std::uint32_t>(ch));
        CHECK(flipGlyph(flipGlyph(ch, Flip::Horizontal), Flip::Horizontal) == ch);
        CHECK(flipGlyph(flipGlyph(ch, Flip::Vertical), Flip::Vertical) == ch);
        CHECK(rotateGlyph(rotateGlyph(ch, true), false) == ch);
        CHECK(rotateGlyph(rotateGlyph(ch, false), true) == ch);
        char32_t r = ch;
        for (int i = 0; i < 4; ++i)
            r = rotateGlyph(r, true);
        CHECK(r == ch);
        // a remap lands on a glyph the remaps know (box glyphs stay box glyphs)
        if (glyphs.find(ch) < 40) {
            CHECK(glyphs.find(flipGlyph(ch, Flip::Horizontal)) < 40);
            CHECK(glyphs.find(flipGlyph(ch, Flip::Vertical)) < 40);
            CHECK(glyphs.find(rotateGlyph(ch, true)) < 40);
        }
    }
    // two flips are a half turn
    for (const char32_t ch : glyphs.substr(0, 44))
        CHECK(flipGlyph(flipGlyph(ch, Flip::Horizontal), Flip::Vertical) == rotateGlyph(rotateGlyph(ch, true), true));
}

TEST_CASE("block flips and rotations move cells and remap glyphs") {
    // ab▀
    // c▌d
    CellBlock b(3, 2);
    const std::u32string cells = U"ab▀c▌d";
    for (int i = 0; i < 6; ++i)
        b.at(i % 3, i / 3) = glyph(cells[i], static_cast<std::uint8_t>(i + 1));

    const CellBlock h = transformed(b, Transform::FlipHorizontal);
    CHECK(h.width == 3);
    CHECK(h.at(0, 0).ch == U'▀');
    CHECK(h.at(2, 0).ch == U'a');
    CHECK(h.at(1, 1).ch == U'▐');
    CHECK(h.at(1, 1).fg == b.at(1, 1).fg);

    const CellBlock v = transformed(b, Transform::FlipVertical);
    CHECK(v.at(0, 0).ch == U'c');
    CHECK(v.at(2, 1).ch == U'▄');

    const CellBlock cw = transformed(b, Transform::RotateClockwise);
    REQUIRE(cw.width == 2);
    REQUIRE(cw.height == 3);
    // c a
    // ▀ b
    // d ▐
    CHECK(cw.at(0, 0).ch == U'c');
    CHECK(cw.at(1, 0).ch == U'a');
    CHECK(cw.at(0, 1).ch == U'▀');  // ▌ turned
    CHECK(cw.at(1, 2).ch == U'▐');  // ▀ turned
    CHECK(cw.at(0, 2).ch == U'd');
    CHECK(cw.at(0, 2).fg == b.at(2, 1).fg);

    const CellBlock ccw = transformed(b, Transform::RotateCounterClockwise);
    REQUIRE(ccw.width == 2);
    // ▌ d
    // b ▄
    // a c
    CHECK(ccw.at(0, 0).ch == U'▌');
    CHECK(ccw.at(1, 1).ch == U'▄');
    CHECK(ccw.at(0, 2).ch == U'a');

    CHECK(transformed(h, Transform::FlipHorizontal) == b);
    CHECK(transformed(v, Transform::FlipVertical) == b);
    CHECK(transformed(cw, Transform::RotateCounterClockwise) == b);
    CellBlock r = b;
    for (int i = 0; i < 4; ++i)
        r = transformed(r, Transform::RotateClockwise);
    CHECK(r == b);
    CHECK(transformed(CellBlock{}, Transform::RotateClockwise).empty());
}

TEST_CASE("moving a selection leaves blank cells behind, as one edit") {
    const Canvas cv = canvasOf({U"ab..", U"cd..", U"...."});
    const SelectionEdit e = moveSelection(cv, Selection(CellRect{0, 0, 2, 2}), 1, 1);
    checkWellFormed(cv, e.edit);
    CHECK(e.selection.bounds() == CellRect{1, 1, 2, 2});
    const Canvas out = applied(cv, e.edit);
    CHECK(row(out, 0) == U"  ..");
    CHECK(row(out, 1) == U" ab.");
    CHECK(row(out, 2) == U".cd.");
    Canvas back = out;
    e.edit.revert(back);
    CHECK(back == cv);

    // under mode sees the cells the move cleared as blank
    const SelectionEdit u = moveSelection(cv, Selection(CellRect{0, 0, 2, 2}), 1, 0, PasteMode::Under);
    const Canvas uout = applied(cv, u.edit);
    CHECK(row(uout, 0) == U" a..");  // b's cell was cleared by the lift, so a lands; . is drawn
    CHECK(row(uout, 1) == U" c..");

    // off the canvas: only the clear
    const SelectionEdit off = moveSelection(cv, Selection(CellRect{0, 0, 2, 2}), 10, 0);
    CHECK(off.selection.empty());
    CHECK(row(applied(cv, off.edit), 0) == U"  ..");
}
