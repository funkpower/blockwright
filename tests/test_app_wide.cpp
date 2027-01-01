// Wide pairs in the editor (PLAN §16, slice 2): the document settles every
// edit, the composite shows a pair only where both halves show, rotation
// refuses a pair with a status message, and mirror mode says when a pair
// gets no mirrored copy, and a tool's cells in progress draw a pair beside
// them whole (slice 7). The tests build pairs with Glyph::continuation().

#include "canvas_view.h"
#include "document.h"
#include "main_window.h"
#include "select_tool.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QMouseEvent>
#include <QStatusBar>
#include "undo_stack.h"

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

// Writes 中 and its continuation at (x, y) on the active layer, one edit.
void writePair(Document& doc, int x, int y, std::uint8_t fg = Yellow, std::uint8_t bg = Blue) {
    CellEdit e;
    e.changes.push_back({x, y, doc.layerCanvas().at(x, y), cell(U'中', fg, bg)});
    e.changes.push_back({x + 1, y, doc.layerCanvas().at(x + 1, y), cell(kCont, fg, bg)});
    REQUIRE(doc.edit(e, {}, {}));
}

bool write(Document& doc, int x, int y, const Cell& c) {
    CellEdit e;
    e.changes.push_back({x, y, doc.layerCanvas().at(x, y), c});
    return doc.edit(e, {}, {});
}

} // namespace

TEST_CASE("the document settles an edit over half a pair, and undo puts the pair back", "[wide][app]") {
    MainWindow w;
    Document& doc = *w.document();
    writePair(doc, 2, 0);
    REQUIRE(doc.layerCanvas().at(3, 0).ch.isContinuation());
    REQUIRE(write(doc, 3, 0, cell(U'B', White, Red)));
    CHECK(doc.layerCanvas().at(2, 0).ch == Glyph(U' '));
    CHECK(doc.layerCanvas().at(2, 0).bg == Color::indexed(Blue));
    CHECK(doc.canvas().at(2, 0).ch == Glyph(U' '));
    doc.undoStack()->undo();
    CHECK(doc.layerCanvas().at(2, 0).ch == Glyph(U'中'));
    CHECK(doc.layerCanvas().at(3, 0).ch.isContinuation());
}
