// IRC byte budgets and the export options that change cells: padding and
// fit-to-budget (irc.h).

#include "util.h"

#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/project.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>
#include <span>

using namespace bw;

namespace {

Cell cell(char32_t ch, std::uint8_t fg, std::uint8_t bg) {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    return c;
}

irc::MircCell solid(std::uint8_t colour) { return {U' ', colour, colour}; }

// A row's line as the ascii script sends it (irc::txtSentBytes): with no
// budget, the size it sends a line that fits whole in.
std::size_t sent(std::span<const irc::MircCell> row, std::size_t budget = 1 << 20, bool swap = false,
                 bool pad = false) {
    return irc::txtSentBytes(irc::encodeMircRow(row, swap, pad), budget);
}

bool same(const irc::MircCell& a, const irc::MircCell& b) {
    return a.ch == b.ch && a.fg == b.fg && a.bg == b.bg;
}

irc::EncodeOptions fitTo(std::size_t budget) {
    irc::EncodeOptions o;
    o.fit = budget;
    return o;
}

// The golden cocktober (120 rows) with every other solid cell turned into a
// half block of its colour over its other shade (index ^ 8): visible noise
// that costs a colour code a cell, enough to take rows past 407 bytes.
Canvas noisyPiece() {
    Canvas c = parseAnsi(bwtest::readFile(bwtest::dataDir() / "golden" / "cocktober.ans")).canvas;
    for (int y = 0; y < c.height(); ++y)
        for (int x = 1; x < c.width(); x += 2) {
            Cell& k = c.at(x, y);
            if ((k.ch != U' ' && k.ch != U'█') || !k.fg.isIndexed() || !k.bg.isIndexed())
                continue;
            const int colour = k.ch == U' ' ? k.bg.index : k.fg.index;
            k = cell(U'▀', std::uint8_t(colour), std::uint8_t((colour ^ 8) & 15));
        }
    return c;
}

} // namespace

TEST_CASE("pad keeps trailing black cells and ends the row on a black block") {
    Canvas c(4, 1);
    c.at(0, 0) = cell(U'X', LightRed, Black);
    irc::EncodeOptions pad;
    pad.pad = true;
    const std::string plain = irc::encodeCanvas(c)[0];
    const std::string padded = irc::encodeCanvas(c, pad)[0];
    CHECK(plain == "\x03" "4,1X");
    CHECK(padded == "\x03" "4,1X  \x03" "1█");
    // a row that ends on a coloured cell is the same either way
    Canvas red(2, 1);
    red.at(0, 0) = cell(U'X', LightRed, Black);
    red.at(1, 0) = cell(U' ', Grey, Red);
    CHECK(irc::encodeCanvas(red, pad) == irc::encodeCanvas(red));
}

TEST_CASE("fitCells merges the least visible colours first") {
    // red (4) with, in the first half, mIRC 52 between: the same #ff0000;
    // in the second half dark blue (12) between
    std::vector<irc::MircCell> row;
    for (int i = 0; i < 30; ++i) {
        row.push_back(solid(4));
        row.push_back(solid(i < 15 ? 52 : 12));
    }
    std::vector<irc::MircCell> merged = row;
    for (auto& m : merged)
        if (m.bg == 52)
            m = solid(4);
    const std::size_t budget = sent(merged);
    REQUIRE(sent(row, budget) > budget);
    const auto out = irc::fitCells(row, budget);
    CHECK(sent(out, budget) <= budget);
    int changed = 0;
    for (std::size_t x = 0; x < row.size(); ++x) {
        INFO("cell " << x);
        if (row[x].bg != 52)
            CHECK(same(out[x], row[x]));
        else if (!same(out[x], row[x])) {
            CHECK(same(out[x], solid(4)));
            ++changed;
        }
    }
    CHECK(changed > 0);
}

TEST_CASE("fitCells never changes text, and gives back a row it can't fit") {
    std::vector<irc::MircCell> row;
    for (int i = 0; i < 20; ++i)
        row.push_back({U'a', std::uint8_t(i % 2 ? 4 : 9), 1});
    const std::size_t budget = sent(row) - 1;
    const auto out = irc::fitCells(row, budget);
    for (std::size_t x = 0; x < row.size(); ++x)
        CHECK(same(out[x], row[x]));

    // half blocks beside the text fit; the text stays
    std::vector<irc::MircCell> mixed;
    for (int i = 0; i < 20; ++i) {
        mixed.push_back({U'a', 0, 1});
        mixed.push_back({U'▀', 4, std::uint8_t(i % 2 ? 52 : 5)});
    }
    const std::size_t size = sent(mixed);
    const auto fitted = irc::fitCells(mixed, size - 20);
    CHECK(sent(fitted, size - 20) <= size - 20);
    for (std::size_t x = 0; x < mixed.size(); x += 2)
        CHECK(same(fitted[x], mixed[x]));
}

TEST_CASE("a 120-row piece over the budget exports with every line sent in 407 bytes") {
    const Canvas c = noisyPiece();
    REQUIRE(c.height() == 120);
    const auto plain = irc::exportCanvas(c);
    REQUIRE(irc::txtOverBudget(plain, 407).size() >= 10);
    const auto o = fitTo(407);
    const auto lines = irc::exportCanvas(c, o);
    CHECK(lines.size() == plain.size());
    CHECK(irc::txtOverBudget(lines, 407).empty());
    // only the rows that were over changed
    const auto rows = irc::encodeCanvas(c, o);
    const auto rawRows = irc::encodeCanvas(c);
    for (int y = 0; y < c.height(); ++y) {
        INFO("row " << y);
        const auto line = irc::encodeLine(c, y, o);
        CHECK(line.text == rows[std::size_t(y)]);
        CHECK((line.merged > 0) == (irc::txtSentBytes(rawRows[std::size_t(y)], 407) > 407));
    }
}

TEST_CASE("fitCells fits a row written within the budget but sent over it (#364)") {
    // half blocks, a new pair of one-digit colours each cell: the encoder
    // writes "\x03" "4,2", the ascii script sends "\x03" "04,02", so the
    // longest such row written in 407 bytes is sent in more
    std::vector<irc::MircCell> row;
    for (int i = 0; i < 80; ++i) {
        std::vector<irc::MircCell> next = row;
        next.push_back({U'▀', std::uint8_t(2 + i % 8), std::uint8_t(2 + (i + 3) % 8)});
        if (irc::encodeMircRow(next).size() > 407)
            break;
        row = std::move(next);
    }
    REQUIRE(irc::encodeMircRow(row).size() <= 407);
    REQUIRE(sent(row, 407) > 407);
    const auto out = irc::fitCells(row, 407);
    REQUIRE(out.size() == row.size());
    CHECK_FALSE(std::equal(out.begin(), out.end(), row.begin(), same));
    CHECK(sent(out, 407) <= 407);
}
