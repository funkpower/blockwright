// The IRC target (#350): the 99 swatches, what is sent, what an .ans loses
// and what lint says about it.

#include "util.h"

#include "blockwright/irc.h"
#include "blockwright/lint_rules.h"
#include "blockwright/mirc.h"
#include "blockwright/palette.h"
#include "blockwright/ramp.h"
#include "blockwright/target.h"
#include "blockwright/xbin.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

using namespace bw;
using namespace bw::lint;
namespace fs = std::filesystem;

namespace {

Canvas oneCell(char32_t ch, Color fg, Color bg) {
    Canvas c(1, 1);
    c.at(0, 0).ch = ch;
    c.at(0, 0).fg = fg;
    c.at(0, 0).bg = bg;
    return c;
}

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at < text.size()) {
        const size_t nl = text.find('\n', at);
        out.push_back(text.substr(at, nl - at));
        at = nl == std::string::npos ? text.size() : nl + 1;
    }
    return out;
}

} // namespace

TEST_CASE("an .ans, XBIN or BIN counts the cells whose colour it quantises", "[target][ansi]") {
    const Color off = swatchColor(77);                     // no palette entry has it
    const Rgb red = kPalette[12];
    const Color exact = Color::fromRgb(red);                // a palette entry's own RGB
    auto count = [](const Canvas& c) {
        AnsiDocument d;
        d.canvas = c;
        const int ans = writeAnsi(d).coloursQuantised;
        CHECK(writeXbin(d).coloursQuantised == ans);
        CHECK(writeBin(d).coloursQuantised == ans);
        return ans;
    };
    CHECK(count(oneCell(U'X', off, Color::indexed(0))) == 1);
    CHECK(count(oneCell(U'X', Color::indexed(7), off)) == 1);
    CHECK(count(oneCell(U'X', off, off)) == 1);  // a cell, not a colour
    CHECK(count(oneCell(U'X', exact, exact)) == 0);
    // a colour that doesn't show isn't lost
    CHECK(count(oneCell(U' ', off, Color::indexed(0))) == 0);
    CHECK(count(oneCell(U'█', Color::indexed(7), off)) == 0);
    Canvas t = oneCell(U'X', off, off);
    t.at(0, 0).transparent = true;
    CHECK(count(t) == 0);
    // a wide pair is one glyph
    Canvas wide(2, 1);
    wide.at(0, 0).ch = U'\u4e2d';
    wide.at(0, 0).fg = off;
    wide.at(1, 0).ch = Glyph::continuation();
    wide.at(1, 0).fg = off;
    CHECK(quantisedColourCount(wide) == 1);

    AnsiDocument d;
    d.canvas = oneCell(U'X', off, Color::indexed(0));
    CHECK(writeAnsi(d).lossy());
    d.canvas = oneCell(U'X', exact, Color::indexed(0));
    CHECK_FALSE(writeAnsi(d).lossy());
}

// Every golden piece is indexed only, so it sends the same bytes, and the
// golden-irc bytes, under either target.
TEST_CASE("golden pieces send golden-irc's bytes under both targets", "[target][irc]") {
    std::vector<fs::path> pieces;
    for (const auto& e : fs::directory_iterator(bwtest::dataDir() / "golden"))
        if (e.path().extension() == ".ans")
            pieces.push_back(e.path());
    std::sort(pieces.begin(), pieces.end());
    REQUIRE(pieces.size() >= 12);
    for (const auto& p : pieces) {
        DYNAMIC_SECTION(p.filename().string()) {
            const std::string want = bwtest::readFile(bwtest::dataDir() / "golden-irc" / (p.stem().string() + ".txt"));
            const AnsiDocument doc = parseAnsi(bwtest::readFile(p));
            for (Target t : {Target::Ansi, Target::Irc}) {
                INFO(targetName(t));
                const auto lines = irc::exportCanvas(irc::sentCanvas(doc.canvas, doc.ice, t));
                CHECK(lines.size() == splitLines(want).size());
                CHECK(irc::joinLines(lines) == want);
            }
        }
    }
}
