// The undo history's memory budget (PLAN §4, Undo; #701).

#include "blockwright/canvas_size.h"
#include "blockwright/edit.h"
#include "blockwright/selection.h"

#include "document.h"
#include "undo_stack.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>

#include <memory>

using namespace bw;

namespace {

// One step: the active layer's cell (x, 0) made `ch`.
void put(Document& d, int x, char32_t ch) {
    const Cell before = d.layerCanvas().at(x, 0);
    Cell after = before;
    after.ch = Glyph(ch);
    CellEdit e;
    e.changes.push_back({x, 0, before, after});
    REQUIRE(d.edit(e));
}

char32_t at(const Document& d, int x) { return d.layerCanvas().at(x, 0).ch.codePoint().value_or(0); }

// A document of 8x2 cells whose history holds `steps` one-cell steps, and
// the bytes one of them counts for.
std::int64_t budgetFor(Document& d, int steps) {
    d.clear(8, 2, true);
    put(d, 7, U'z');
    const std::int64_t one = d.undoStack()->bytes();
    REQUIRE(one > 0);
    d.undoStack()->undo();
    d.clear(8, 2, true);
    d.undoStack()->setBudget(one * steps);
    return one;
}

} // namespace

TEST_CASE("the undo history drops its oldest steps past its budget", "[undo-budget]") {
    Document d;
    budgetFor(d, 3);
    UndoStack* s = d.undoStack();
    put(d, 0, U'A');
    put(d, 1, U'B');
    put(d, 2, U'C');
    CHECK(s->count() == 3);
    put(d, 3, U'D');
    put(d, 4, U'E');
    CHECK(s->count() == 3);
    CHECK(s->index() == 3);
    CHECK(s->bytes() <= s->budget());

    // undo stops at the oldest step kept: C, D and E come off, A and B stay
    for (int i = 0; i < 3; ++i)
        s->undo();
    CHECK_FALSE(s->canUndo());
    CHECK(at(d, 0) == U'A');
    CHECK(at(d, 1) == U'B');
    CHECK(at(d, 2) == U' ');
    CHECK(at(d, 4) == U' ');
    s->undo();
    CHECK(at(d, 1) == U'B');
    CHECK(s->index() == 0);

    // and redo brings each back
    for (int i = 0; i < 3; ++i)
        s->redo();
    CHECK(at(d, 2) == U'C');
    CHECK(at(d, 3) == U'D');
    CHECK(at(d, 4) == U'E');
    CHECK_FALSE(s->canRedo());
}

TEST_CASE("the newest step is kept though it alone is over the budget", "[undo-budget]") {
    Document d;
    d.clear(8, 2, true);
    UndoStack* s = d.undoStack();
    s->setBudget(1);
    put(d, 0, U'A');
    CHECK(s->count() == 1);
    put(d, 1, U'B');
    CHECK(s->count() == 1);
    CHECK(s->undoText() == QStringLiteral("Edit"));
    s->undo();
    CHECK(at(d, 1) == U' ');
    CHECK(at(d, 0) == U'A');
    CHECK_FALSE(s->canUndo());
    s->redo();
    CHECK(at(d, 1) == U'B');
}

TEST_CASE("a dropped clean step leaves the document modified through undo", "[undo-budget]") {
    Document d;
    UndoStack* s = d.undoStack();

    SECTION("the blank document's clean state") {
        budgetFor(d, 3);
        CHECK_FALSE(d.isModified());
        for (int x = 0; x < 4; ++x)
            put(d, x, U'A' + char32_t(x));
        CHECK(s->cleanIndex() == -1);
        while (s->canUndo())
            s->undo();
        // A stays, so the blank canvas the document was clean at is gone
        CHECK(at(d, 0) == U'A');
        CHECK(d.isModified());
        CHECK_FALSE(s->isClean());
    }

    SECTION("a save after the first step") {
        budgetFor(d, 3);
        put(d, 0, U'A');
        s->setClean();
        CHECK_FALSE(d.isModified());
        put(d, 1, U'B');
        put(d, 2, U'C');
        put(d, 3, U'D');
        // A went; the saved state is still the oldest one undo reaches
        CHECK(s->count() == 3);
        CHECK(s->cleanIndex() == 0);
        CHECK(d.isModified());
        while (s->canUndo())
            s->undo();
        CHECK_FALSE(d.isModified());
        s->redo();
        CHECK(d.isModified());

        s->redo();
        s->redo();
        put(d, 4, U'E');
        // now B went too: the saved state can't be reached
        CHECK(s->cleanIndex() == -1);
        while (s->canUndo())
            s->undo();
        CHECK(at(d, 1) == U'B');
        CHECK(d.isModified());
    }
}

TEST_CASE("undone steps count toward the undo budget and still redo", "[undo-budget]") {
    Document d;
    const std::int64_t one = budgetFor(d, 3);
    UndoStack* s = d.undoStack();
    put(d, 0, U'A');
    put(d, 1, U'B');
    put(d, 2, U'C');
    s->undo();
    s->undo();
    CHECK(at(d, 1) == U' ');
    s->redo();
    CHECK(at(d, 1) == U'B');
    s->undo();

    // B and C, undone, hold two steps' bytes: with room for two, A goes
    s->setBudget(one * 2);
    CHECK(s->count() == 2);
    CHECK(s->index() == 0);
    CHECK_FALSE(s->canUndo());
    CHECK(at(d, 0) == U'A');
    s->redo();
    s->redo();
    CHECK(at(d, 1) == U'B');
    CHECK(at(d, 2) == U'C');
    s->undo();
    s->undo();
    CHECK(at(d, 1) == U' ');
    CHECK(at(d, 0) == U'A');
}

TEST_CASE("the Undo action turns off at the oldest step kept", "[undo-budget]") {
    Document d;
    budgetFor(d, 2);
    UndoStack* s = d.undoStack();
    const std::unique_ptr<QAction> undo(s->createUndoAction(nullptr, QStringLiteral("&Undo")));
    put(d, 0, U'A');
    put(d, 1, U'B');
    put(d, 2, U'C');
    CHECK(undo->isEnabled());
    CHECK(undo->text() == QStringLiteral("&Undo Edit"));
    undo->trigger();
    undo->trigger();
    CHECK_FALSE(undo->isEnabled());
    CHECK(undo->text() == QStringLiteral("&Undo"));
    CHECK(at(d, 0) == U'A');
}

TEST_CASE("a Canvas Size step counts the layer cells it keeps", "[undo-budget]") {
    Document d;
    d.clear(40, 20, true);
    UndoStack* s = d.undoStack();
    REQUIRE(s->bytes() == 0);
    REQUIRE(d.resizeCanvas(41, 20, Anchor::TopLeft, Selection{}, Cursor{}));
    REQUIRE(s->count() == 1);
    CHECK(s->bytes() >= std::int64_t(40 * 20 * sizeof(Cell)));
}
