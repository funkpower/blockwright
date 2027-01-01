// The IRC view (irc_view.h): lines read back as a client reads mIRC codes,
// what IRC drops, and each line cut at the byte budget.

#include "blockwright/ansi.h"
#include "blockwright/halfblock.h"
#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/ramp.h"
#include "util.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace bw;
using namespace bw::irc;

namespace {

Cell cell(char32_t g, std::uint8_t fg, std::uint8_t bg) {
    Cell c;
    c.ch = g;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    return c;
}

// What a cell shows, whichever of the glyphs that draw it the encoder
// picked: half blocks, full blocks and spaces as their top and bottom
// colours, ▌ ▐ as their left and right ones, anything else as itself.
std::tuple<char32_t, int, int> shown(char32_t ch, int fg, int bg) {
    switch (ch) {
    case U' ': return {U'▀', bg, bg};
    case U'█': return {U'▀', fg, fg};
    case U'▀': return {U'▀', fg, bg};
    case U'▄': return {U'▀', bg, fg};
    case U'▌': return {U'▌', fg, bg};
    case U'▐': return {U'▌', bg, fg};
    default: return {ch, fg, bg};
    }
}

// The view's colours are all RGB.
std::uint32_t rgb(const Color& c) {
    REQUIRE_FALSE(c.isIndexed());
    const Rgb v = c.rgb;
    return std::uint32_t(v.r) << 16 | std::uint32_t(v.g) << 8 | v.b;
}

} // namespace

TEST_CASE("a line is read as a client reads mIRC codes", "[irc][view]") {
    auto line = decodeLine("\x03" "04,02A\x03" "B\x03" "5,X\x03" "123\x16R\x0fZ\x02\x1f!");
    REQUIRE(line.size() == 8);
    CHECK((line[0].cell.ch == U'A' && line[0].cell.fg == 4 && line[0].cell.bg == 2));
    // ^C alone resets both colours
    CHECK((line[1].cell.ch == U'B' && line[1].cell.fg == kClientColour && line[1].cell.bg == kClientColour));
    // a comma with no digit after it is a glyph, and the background stays
    CHECK((line[2].cell.ch == U',' && line[2].cell.fg == 5 && line[2].cell.bg == kClientColour));
    CHECK(line[3].cell.ch == U'X');
    // two digits at most: 12, then a '3'
    CHECK((line[4].cell.ch == U'3' && line[4].cell.fg == 12));
    // ^V swaps the colours
    CHECK((line[5].cell.ch == U'R' && line[5].cell.fg == kClientColour && line[5].cell.bg == 12));
    // ^O resets them; ^B and ^_ change no colour
    CHECK((line[6].cell.ch == U'Z' && line[6].cell.fg == kClientColour && line[6].cell.bg == kClientColour));
    CHECK(line[7].cell.ch == U'!');
    // each glyph's end, in bytes
    CHECK(line[0].end == 7);
    CHECK(line[7].end == 24);

    // UTF-8: a glyph ends after its last byte; a bad byte is one U+FFFD
    line = decodeLine("é▀\xff" "a\xe2\x96");
    REQUIRE(line.size() == 6);
    CHECK((line[0].cell.ch == U'é' && line[0].end == 2));
    CHECK((line[1].cell.ch == U'▀' && line[1].end == 5));
    CHECK((line[2].cell.ch == U'�' && line[2].end == 6));
    CHECK((line[3].cell.ch == U'a' && line[3].end == 7));
    // a cut-off sequence: its lead byte, then the stray continuation byte
    CHECK((line[4].cell.ch == U'�' && line[4].end == 8));
    CHECK((line[5].cell.ch == U'�' && line[5].end == 9));
    // an overlong form isn't a glyph
    CHECK(decodeLine("\xc0\xaf").size() == 2);
    // colour 99 is the client's own
    CHECK(decodeLine("\x03" "99,99a").front().cell.fg == kClientColour);
    CHECK(decodeLine("").empty());
}

TEST_CASE("a line over the budget is cut as the sender cuts its own encoding of it", "[irc][view]") {
    // twenty times four half blocks, each pair of colours new: the export
    // writes one-digit codes ("\x03" "4,2"), the sender's encoding two
    // ("\x03" "04,02"), so it carries fewer cells in the same bytes
    const std::uint8_t pairs[4][2] = {{LightRed, Blue}, {Yellow, Green}, {White, Magenta}, {LightCyan, Red}};
    Canvas c(80, 1);
    for (int x = 0; x < 80; ++x)
        c.at(x, 0) = cell(kUpperHalf, pairs[x % 4][0], pairs[x % 4][1]);
    const auto lines = encodeCanvas(c);
    REQUIRE(lines[0].size() == 580);
    // the export's own glyphs: 56 end within 406 bytes
    const auto cells = decodeLine(lines[0]);
    REQUIRE(cells[55].end <= 406);
    REQUIRE(cells[56].end > 406);
    // ascii.fit(line, 407) sends 405 bytes that carry 45 cells
    const View v = ircView(c, 407);
    CHECK(v.rows[0].cut());
    CHECK(v.rows[0].kept == 80);
    CHECK(v.rows[0].bytes == 580);
    CHECK(v.rows[0].shown == 45);
    CHECK(rgb(v.canvas.at(44, 0).bg) != kClientBackground);
    for (int x = 45; x < 80; ++x)
        CHECK(rgb(v.canvas.at(x, 0).bg) == kClientBackground);
    // the cells shown are the export's: ▀ in its own colours
    CHECK(v.canvas.at(44, 0).ch == kUpperHalf);
    CHECK(rgb(v.canvas.at(0, 0).fg) == kMircRgb[4]);
    CHECK(rgb(v.canvas.at(0, 0).bg) == kMircRgb[2]);
    // a budget the export fits is not one the script sends it whole in: it
    // writes the line again with two-digit codes first
    CHECK(ircView(c, 580).rows[0].cut());
    const std::size_t whole = txtSentBytes(lines[0], 0);
    CHECK(whole > 580);
    CHECK(ircView(c, whole).rows[0].shown == 80);
    CHECK(ircView(c, whole - 1).rows[0].cut());
}
