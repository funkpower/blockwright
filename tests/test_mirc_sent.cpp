// The row encoder counts bytes as WeeChat's ascii script sends them (#411).

#include "portable_random.h"
#include "util.h"

#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/mirc.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <random>

using namespace bw;
using irc::MircCell;
namespace fs = std::filesystem;

namespace {

constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();

// The size the script sends a line in before any cut: what the encoder
// predicts.
std::size_t sent(const std::string& line) { return irc::txtSentBytes(line, kNoBudget); }

// A row as the export hands it to the encoder (encodeCells): trailing black
// spaces dropped unless underlined.
std::vector<MircCell> exportRow(const Canvas& canvas, int y) {
    std::vector<Cell> row;
    for (int x = 0; x < canvas.width(); ++x)
        row.push_back(canvas.at(x, y));
    std::vector<MircCell> cells = irc::mircRow(row);
    while (!cells.empty() && cells.back().ch == U' ' && cells.back().bg == 1 && !attr::showsOnBlank(cells.back().attrs))
        cells.pop_back();
    return cells;
}

struct Checked {
    std::uint64_t sent = 0, writtenMinSent = 0;
};

// The encoder's line sends no more than the line with the fewest bytes as
// written, and its own count of the bytes sent is the script's.
Checked check(std::span<const MircCell> cells, bool swapShades, bool solidEnd) {
    using irc::detail::Objective;
    const auto bySent = irc::detail::encodeMircRowWith(cells, swapShades, solidEnd, Objective::Sent);
    const auto byWritten = irc::detail::encodeMircRowWith(cells, swapShades, solidEnd, Objective::Written);
    CHECK(bySent.line == irc::encodeMircRow(cells, swapShades, solidEnd));
    CHECK(bySent.written == bySent.line.size());
    CHECK(byWritten.written == byWritten.line.size());
    CHECK(bySent.sent == sent(bySent.line));
    CHECK(byWritten.sent == sent(byWritten.line));
    CHECK(sent(bySent.line) <= sent(byWritten.line));
    // at every budget: the script sends a line over its budget in its own
    // shortest encoding where that is shorter, so the sizes step at each
    // line's own size
    const std::size_t a = sent(bySent.line), b = sent(byWritten.line);
    for (const std::size_t budget : {std::size_t(0), a ? a - 1 : 0, a, b ? b - 1 : 0, b, irc::kEfnetWeechatBudget}) {
        INFO("budget " << budget);
        CHECK(irc::txtSentBytes(bySent.line, budget) <= irc::txtSentBytes(byWritten.line, budget));
    }
    // of lines that send the same, the one written shortest
    if (sent(bySent.line) == sent(byWritten.line))
        CHECK(bySent.written == byWritten.written);
    return {sent(bySent.line), sent(byWritten.line)};
}

} // namespace

TEST_CASE("the encoder sends a golden row in no more bytes than the shortest written row") {
    std::vector<fs::path> pieces;
    for (const auto& e : fs::directory_iterator(bwtest::dataDir() / "golden"))
        if (e.path().extension() == ".ans")
            pieces.push_back(e.path());
    std::sort(pieces.begin(), pieces.end());
    REQUIRE(pieces.size() >= 12);
    std::uint64_t total = 0, writtenMin = 0;
    for (const auto& p : pieces) {
        const Canvas canvas = parseAnsi(bwtest::readFile(p)).canvas;
        for (int y = 0; y < canvas.height(); ++y) {
            INFO(p.filename().string() << " row " << y + 1);
            const Checked c = check(exportRow(canvas, y), false, false);
            total += c.sent;
            writtenMin += c.writtenMinSent;
        }
    }
    // the goldens send fewer bytes in all
    CHECK(total < writtenMin);
}

TEST_CASE("the encoder sends a random row in no more bytes than the shortest written row") {
    // blocks, shades, a letter, a digit and a comma (which a colour number
    // can swallow), formatted or not, in colours of one and two digits; now
    // and then a wide character, a combining mark in a cell of its own or a
    // control, which the script joins or drops
    constexpr char32_t kGlyphs[] = {U' ', U'█', U'▀', U'▄', U'▌', U'▐', U'░', U'▒', U'▓', U'a', U'1', U',', U' '};
    constexpr char32_t kRare[] = {U'中', U'\u0301', U'\x01', U'\t'};
    constexpr std::uint8_t kColours[] = {0, 1, 2, 3, 4, 7, 10, 12, 15, 52, 98};
    constexpr std::uint8_t kAttrs[] = {attr::Bold, attr::Italic, attr::Underline};
    std::mt19937 rng(411);
    int formatted = 0;
    for (int n = 0; n < 20000; ++n) {
        const int width = 1 + int(bwtest::below(rng, 24));
        // one colour in three of the row's few, so runs and repeats occur
        const int palette = 2 + int(bwtest::below(rng, 4));
        std::vector<std::uint8_t> colours;
        for (int i = 0; i < palette; ++i)
            colours.push_back(kColours[bwtest::below(rng, std::size(kColours))]);
        const bool withAttrs = n % 2 == 1;
        std::vector<MircCell> row;
        for (int x = 0; x < width; ++x) {
            MircCell c;
            c.ch = bwtest::below(rng, 40) == 0 ? kRare[bwtest::below(rng, std::size(kRare))]
                                               : kGlyphs[bwtest::below(rng, std::size(kGlyphs))];
            c.fg = colours[bwtest::below(rng, colours.size())];
            c.bg = colours[bwtest::below(rng, colours.size())];
            if (withAttrs && bwtest::below(rng, 3) == 0)
                for (const std::uint8_t a : kAttrs)
                    if (bwtest::below(rng, 2))
                        c.attrs |= a;
            formatted += c.attrs ? 1 : 0;
            row.push_back(c);
            if (c.ch == Glyph(U'中')) {
                // its continuation, in the lead's colours or others
                MircCell cont = c;
                cont.ch = Glyph::continuation();
                if (bwtest::below(rng, 2)) {
                    cont.fg = colours[bwtest::below(rng, colours.size())];
                    cont.bg = colours[bwtest::below(rng, colours.size())];
                }
                row.push_back(cont);
                ++x;
            }
        }
        const bool swapShades = bwtest::below(rng, 2), solidEnd = bwtest::below(rng, 2);
        INFO("row " << n);
        check(row, swapShades, solidEnd);
    }
    CHECK(formatted > 10000);
}
