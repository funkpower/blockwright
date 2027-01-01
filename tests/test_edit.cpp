// Keyboard editing commands: cursor movement, typing, Backspace/Delete, and
// cell deltas applied and reverted.

#include "blockwright/ansi.h"
#include "blockwright/brush.h"
#include "blockwright/brushes/despeckle.h"
#include "blockwright/cp437.h"
#include "blockwright/edit.h"
#include "blockwright/glyph_sets.h"
#include "blockwright/layer.h"
#include "blockwright/ramp.h"
#include "blockwright/selection.h"
#include "blockwright/target.h"
#include "blockwright/width.h"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>

using namespace bw;

TEST_CASE("typing writes the glyph in the pen's colours and moves right") {
    Canvas cv(3, 2);
    Pen pen{Color::indexed(Yellow), Color::indexed(Blue)};
    EditResult r = typeGlyph(cv, {1, 1}, U'A', pen);
    REQUIRE(r.edit.changes.size() == 1);
    const CellChange& c = r.edit.changes[0];
    CHECK(c.x == 1);
    CHECK(c.y == 1);
    CHECK(c.before == Cell{});
    CHECK(c.after == Cell{U'A', Color::indexed(Yellow), Color::indexed(Blue), 0, false});
    CHECK(r.cursor == Cursor{2, 1});

    r.edit.apply(cv);
    CHECK(cv.at(1, 1).ch == U'A');

    // the last column: written, the cursor stays, past the glyph
    r = typeGlyph(cv, {2, 1}, U'B', pen);
    CHECK(r.edit.changes.size() == 1);
    CHECK(r.cursor == Cursor{2, 1, true});
    // and stays past it typing there again
    CHECK(typeGlyph(cv, r.cursor, U'C', pen).cursor == Cursor{2, 1, true});
}

TEST_CASE("an edit reverts to the canvas it was made on") {
    Canvas cv(4, 2);
    cv.at(3, 1).ch = U'z';
    const Canvas start = cv;
    Pen pen{Color::indexed(LightRed), Color::indexed(Black)};
    CellEdit all;
    Cursor c{2, 1};
    for (char32_t ch : {U'h', U'i'}) {
        const EditResult r = typeGlyph(cv, c, ch, pen);
        r.edit.apply(cv);
        all.changes.insert(all.changes.end(), r.edit.changes.begin(), r.edit.changes.end());
        c = r.cursor;
    }
    // both writes landed: the second on the last column, over the z
    CHECK(cv.at(2, 1).ch == U'h');
    CHECK(cv.at(3, 1).ch == U'i');
    const Canvas after = cv;
    all.revert(cv);
    CHECK(cv == start);
    all.apply(cv);
    CHECK(cv == after);
}

// PLAN §16, Cursor and typing (#334 slice 8).
namespace {

const TypingOptions kUnicode{TypingPolicy::Unicode};

// A row of `w` cells with 中 as a pair at `x`.
Canvas withPair(int w, int x, char32_t wide = U'中') {
    Canvas cv(w, 1);
    cv.at(x, 0).ch = wide;
    cv.at(x + 1, 0).ch = Glyph::continuation();
    return cv;
}

// `r`'s edit settled (settleWide, as Document::edit does) and applied.
void land(Canvas& cv, const EditResult& r) { settleWide(cv, r.edit).apply(cv); }

} // namespace

TEST_CASE("typing a wide cluster writes the pair and moves two cells", "[wide]") {
    const Pen pen{Color::indexed(Red), Color::indexed(Blue)};
    Canvas cv(5, 1);
    EditResult r = typeCluster(cv, {0, 0}, U"中", pen, kUnicode);
    CHECK(r.cursor == Cursor{2, 0});
    CHECK(r.notice.empty());
    land(cv, r);
    CHECK(cv.at(0, 0) == Cell{U'中', pen.fg, pen.bg, 0, false});
    CHECK(cv.at(1, 0) == Cell{Glyph::continuation(), pen.fg, pen.bg, 0, false});
    // a CP437 document refuses it and says which, changing nothing
    r = typeCluster(Canvas(5, 1), {0, 0}, U"中", pen, {});
    CHECK(r.edit.empty());
    CHECK(r.rejected == U"中");
    CHECK(r.cursor == Cursor{0, 0});
    // onto the last two columns: the cursor stays on the lead, past the end
    r = typeCluster(cv, {3, 0}, U"👍", pen, kUnicode);
    CHECK(r.cursor == Cursor{3, 0, true});
    land(cv, r);
    CHECK(cv.at(3, 0).ch == Glyph(U'👍'));
    CHECK(cv.at(4, 0).ch.isContinuation());
    // and typing again there overwrites that pair
    r = typeCluster(cv, r.cursor, U"国", pen, kUnicode);
    CHECK(r.cursor == Cursor{3, 0, true});
    land(cv, r);
    CHECK(cv.at(3, 0).ch == Glyph(U'国'));
    CHECK(cv.at(4, 0).ch.isContinuation());
    // so does a key's text, which the app types with replaceText
    r = replaceText(cv, r.cursor, 0, 0, U"中", pen, Cell{}, kUnicode);
    CHECK(r.cursor == Cursor{3, 0, true});
    CHECK(r.notice.empty());
    land(cv, r);
    CHECK(cv.at(3, 0).ch == Glyph(U'中'));
    CHECK(cv.at(4, 0).ch.isContinuation());
    // and a narrow one there is written on the lead, as typed on it
    r = replaceText(cv, r.cursor, 0, 0, U"a", pen, Cell{}, kUnicode);
    CHECK(r.cursor == Cursor{4, 0});
    land(cv, r);
    CHECK(cv.at(3, 0).ch == Glyph(U'a'));
    CHECK(cv.at(4, 0).ch == Glyph(U' '));
    // on the last column it is refused, with a notice
    Canvas row(5, 1);
    r = typeCluster(row, {4, 0}, U"中", pen, kUnicode);
    CHECK(r.edit.empty());
    CHECK(r.cursor == Cursor{4, 0});
    CHECK(r.notice == "中 doesn't fit on the last column; not typed");
    // a one-column canvas has only the last column
    CHECK(typeCluster(Canvas(1, 1), {0, 0}, U"中", pen, kUnicode).edit.empty());
}

TEST_CASE("Backspace and Delete clear the whole pair", "[wide]") {
    Canvas cv = withPair(5, 1);
    EditResult r = backspace(cv, {3, 0});
    CHECK(r.cursor == Cursor{1, 0});
    land(cv, r);
    CHECK(cv.at(1, 0) == Cell{});
    CHECK(cv.at(2, 0) == Cell{});
    cv = withPair(5, 1);
    r = deleteCell(cv, {1, 0});
    CHECK(r.cursor == Cursor{1, 0});
    land(cv, r);
    CHECK(cv.at(1, 0) == Cell{});
    CHECK(cv.at(2, 0) == Cell{});
    // a Delete on the continuation clears the pair from its lead
    cv = withPair(5, 1);
    r = deleteCell(cv, {2, 0});
    CHECK(r.cursor == Cursor{1, 0});
    CHECK(r.edit.changes.size() == 2);
    // past the end on a pair's lead: Backspace clears that pair and stays
    cv = withPair(5, 3);
    r = backspace(cv, {3, 0, true});
    CHECK(r.cursor == Cursor{3, 0});
    land(cv, r);
    CHECK(cv.at(3, 0) == Cell{});
    CHECK(cv.at(4, 0) == Cell{});
    // to a transparent blank on an upper layer
    cv = withPair(5, 1);
    land(cv, backspace(cv, {3, 0}, transparentCell()));
    CHECK(cv.at(1, 0).transparent);
    CHECK(cv.at(2, 0).transparent);
    CHECK_FALSE(cv.at(2, 0).ch.isContinuation());
}

namespace {

// `canvasEdit` as Document::edit lands it on `l`: fitted, then settled.
std::optional<CellEdit> fitted(const Layer& l, const CellEdit& canvasEdit) {
    std::optional<CellEdit> e = fitLayerEdit(l, canvasEdit);
    if (e)
        *e = settleMarks(l.cells, settleWide(l.cells, std::move(*e)));
    return e;
}

} // namespace

TEST_CASE("mirror typing keeps every pair whole from every column over every pair", "[wide]") {
    enum class Under { Nothing, LoneLead, Pair, PairLeft, PairRight };
    for (const int w : {6, 7})
        for (int x = 0; x < w; ++x)
            for (const Under under : {Under::Nothing, Under::LoneLead, Under::Pair, Under::PairLeft, Under::PairRight}) {
                CAPTURE(w, x, int(under));
                Layer l = makeLayer(LayerKind::Cells, w, 1, "cells");
                l.cells = Canvas(w, 1);
                const auto pairAt = [&](int at) {
                    if (at < 0 || at + 1 >= w)
                        return false;
                    l.cells.at(at, 0).ch = U'国';
                    l.cells.at(at + 1, 0).ch = Glyph::continuation();
                    return true;
                };
                bool set = true;
                switch (under) {
                case Under::Nothing: break;
                case Under::LoneLead: l.cells.at(x, 0).ch = U'中'; break;
                case Under::Pair: set = pairAt(x); break;
                case Under::PairLeft: set = pairAt(x - 1); break;
                case Under::PairRight: set = pairAt(x + 1); break;
                }
                if (!set)
                    continue;
                const Canvas was = l.cells;
                const CellEdit typed = typeCluster(l.cells, {x, 0}, U"中", Pen{}, kUnicode).edit;
                const auto e = fitted(l, mirrorEdit(l.cells, typed));
                REQUIRE(e);
                e->apply(l.cells);
                const auto wide = [](Glyph g) { return g == Glyph(U'中') || g == Glyph(U'国'); };
                for (int c = 0; c < w; ++c) {
                    CAPTURE(c);
                    const Glyph g = l.cells.at(c, 0).ch;
                    if (g.isContinuation()) {
                        // no lone continuation
                        CHECK(c > 0);
                        CHECK((c > 0 && wide(l.cells.at(c - 1, 0).ch)));
                    } else if (wide(g) && !(l.cells.at(c, 0) == was.at(c, 0) && under == Under::LoneLead)) {
                        // every lead with its continuation, but for the
                        // lone one typed nowhere near
                        CHECK((c + 1 < w && l.cells.at(c + 1, 0).ch.isContinuation()));
                    }
                }
                // the pair typed, wherever the cursor put it, and its image
                // when neither overlaps the other or the edge
                int lead = -1;
                for (const CellChange& c : typed.changes)
                    if (c.after.ch == Glyph(U'中') && lead < 0)
                        lead = c.x;
                if (lead < 0 && under == Under::LoneLead && x + 1 < w)
                    lead = x;  // only its continuation changed
                if (lead < 0 || lead + 1 >= w)
                    continue;
                CHECK(l.cells.at(lead, 0).ch == Glyph(U'中'));
                CHECK(l.cells.at(lead + 1, 0).ch.isContinuation());
                const int ml = mirrorColumn(w, lead + 1);
                if (std::abs(ml - lead) >= 2) {
                    CHECK(l.cells.at(ml, 0).ch == Glyph(U'中'));
                    CHECK(l.cells.at(ml + 1, 0).ch.isContinuation());
                }
            }
}
