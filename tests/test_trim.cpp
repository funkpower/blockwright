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

using Kind = lint::Finding::Kind;

Cell letter(char32_t ch = U'A') {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(LightRed);
    return c;
}

Canvas withArt(int w, int h, const CellRect& art) {
    Canvas c(w, h);
    for (int y = art.y; y < art.y + art.height; ++y)
        for (int x = art.x; x < art.x + art.width; ++x)
            c.at(x, y) = letter(char32_t(U'A' + (x + y) % 26));
    return c;
}

std::vector<lint::Finding> of(const std::vector<lint::Finding>& all, Kind k) {
    std::vector<lint::Finding> out;
    for (const lint::Finding& f : all)
        if (f.kind == k)
            out.push_back(f);
    return out;
}

std::vector<std::filesystem::path> goldenPieces() {
    std::vector<std::filesystem::path> out;
    for (const auto& e : std::filesystem::directory_iterator(bwtest::dataDir() / "golden"))
        if (e.is_regular_file() && e.path().extension() == ".ans")
            out.push_back(e.path());
    REQUIRE_FALSE(out.empty());
    return out;
}

} // namespace

TEST_CASE("trimBounds cuts the blank margin on each side, and finds none to cut on a full canvas", "[trim]") {
    for (const CellRect art : {CellRect{2, 0, 8, 6}, CellRect{0, 0, 7, 6}, CellRect{0, 1, 10, 5},
                               CellRect{0, 0, 10, 4}, CellRect{3, 2, 4, 3}, CellRect{0, 0, 10, 6},
                               CellRect{9, 5, 1, 1}}) {
        INFO(art.x << "," << art.y << " " << art.width << "x" << art.height);
        const auto got = trimBounds(withArt(10, 6, art));
        REQUIRE(got);
        CHECK(*got == art);
    }
    // two separate marks: the rectangle spans both
    Canvas c(10, 6);
    c.at(1, 4) = letter();
    c.at(7, 2) = letter();
    CHECK(trimBounds(c) == CellRect{1, 2, 7, 3});
}

TEST_CASE("trimBounds of an all-blank canvas is nothing, whatever its blanks are", "[trim]") {
    Canvas c(6, 4);
    CHECK_FALSE(trimBounds(c));
    c.at(1, 1) = transparentCell();
    c.at(2, 1).ch = Glyph(char32_t(0));
    c.at(3, 1).attrs = attr::Bold | attr::Italic;  // bold and italic draw nothing on a space
    c.at(4, 1).fg = Color::indexed(Yellow);        // a foreground alone draws nothing either
    CHECK_FALSE(trimBounds(c));
    CHECK_FALSE(trimBounds(Canvas(1, 1)));
}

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

TEST_CASE("trimBounds and the lint's blank-edge rule agree cell by cell on the golden pieces", "[trim][lint][golden]") {
    for (const auto& path : goldenPieces()) {
        INFO(path.filename().string());
        const Canvas piece = parseAnsi(bwtest::readFile(path)).canvas;
        // every distinct cell of the piece, judged both ways: blank to Trim
        // when a 1x1 canvas of it has nothing to keep, blank to the lint when
        // a row of it between two drawn rows is all black
        std::vector<Cell> seen;
        for (int y = 0; y < piece.height(); ++y)
            for (int x = 0; x < piece.width(); ++x) {
                const Cell& c = piece.at(x, y);
                if (c.ch.isContinuation() || std::find(seen.begin(), seen.end(), c) != seen.end())
                    continue;
                seen.push_back(c);
                Canvas one(1, 1);
                one.at(0, 0) = c;
                const bool trimBlank = !trimBounds(one);
                Canvas sandwich(1, 3);
                sandwich.at(0, 0) = sandwich.at(0, 2) = letter();
                sandwich.at(0, 1) = c;
                const bool lintBlank = !of(lint::checkRules(sandwich), Kind::TrailingBlack).empty();
                INFO("cell " << x << "," << y);
                CHECK(trimBlank == lintBlank);
                CHECK(trimBlank == irc::isEdgeBlank(c));
            }
        // and the blank rows the lint flags are the rows trimBounds leaves out
        const std::optional<CellRect> rect = trimBounds(piece);
        REQUIRE(rect);
        int flagged = 0;
        for (const lint::Finding& f : of(lint::checkRules(piece), Kind::BlankEdgeRows)) {
            const bool above = f.y == 0 && f.y2 == rect->y - 1;
            const bool below = f.y == rect->y + rect->height && f.y2 == piece.height() - 1;
            CHECK((above || below));
            flagged += f.y2 - f.y + 1;
        }
        CHECK(flagged == piece.height() - rect->height);
    }
}

TEST_CASE("after a trim the lint finds no blank-edge rows on a golden piece set in a blank margin", "[trim][lint][golden]") {
    for (const auto& path : goldenPieces()) {
        INFO(path.filename().string());
        const Canvas piece = parseAnsi(bwtest::readFile(path)).canvas;
        const int w = std::min(piece.width() + 7, kMaxColumns);
        LayerStack stack(w, piece.height() + 5);
        Layer bottom = makeLayer(LayerKind::Cells, w, piece.height() + 5, "Background");
        for (int y = 0; y < bottom.cells.height(); ++y)
            for (int x = 0; x < bottom.cells.width(); ++x)
                bottom.cells.at(x, y) = Cell{};
        // the piece 3 columns in and 2 rows down, as a layer of its own
        Layer art = makeLayer(LayerKind::Cells, piece.width(), piece.height(), "Art", 3, 2);
        art.cells = piece;
        stack.add(std::move(bottom));
        stack.add(std::move(art));
        const Canvas shown = composite(stack, {});
        REQUIRE_FALSE(of(lint::checkRules(shown), Kind::BlankEdgeRows).empty());

        const std::optional<CellRect> rect = trimBounds(shown);
        REQUIRE(rect);
        const LayerStack trimmed = cropCanvas(stack, *rect, 8);
        const Canvas after = composite(trimmed, {});
        CHECK(of(lint::checkRules(after), Kind::BlankEdgeRows).empty());
        CHECK(trimBounds(after) == CellRect{0, 0, rect->width, rect->height});
        for (int y = 0; y < after.height(); ++y)
            for (int x = 0; x < after.width(); ++x)
                if (after.at(x, y) != shown.at(x + rect->x, y + rect->y)) {
                    FAIL_CHECK("cell " << x << "," << y << " isn't the one it was cut from");
                    break;
                }
    }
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
