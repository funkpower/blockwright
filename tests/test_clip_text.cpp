// The selection as system-clipboard text and clipboard text read back into
// cells (PLAN §4, System clipboard).

#include "blockwright/clip_text.h"

#include "blockwright/ansi.h"
#include "blockwright/cp437.h"
#include "blockwright/irc.h"
#include "blockwright/layer.h"
#include "blockwright/palette.h"
#include "blockwright/sauce.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace bw;

namespace {

Cell cell(char32_t ch, std::uint8_t fg = Grey, std::uint8_t bg = Black) {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    return c;
}

// Two rows: "Ab" and a blank over "xy" and a space on cyan.
CellBlock sample() {
    CellBlock b(3, 2);
    b.at(0, 0) = cell(U'A', Red, Blue);
    b.at(1, 0) = cell(U'b', Yellow, Green);
    b.at(2, 0) = cell(U' ');
    b.at(0, 1) = cell(U'x', White, Magenta);
    b.at(1, 1) = cell(U'y');
    b.at(2, 1) = cell(U' ', Grey, Cyan);
    return b;
}

// `b` as readText gives it back: the row's trailing blank is a hole.
CellBlock readBack(CellBlock b) {
    b.at(2, 0) = transparentCell();
    return b;
}

} // namespace

TEST_CASE("IRC text is the encoder's lines and reads back as the cells") {
    const CellBlock b = sample();
    const std::string irc = clip::ircText(b, true, Target::Irc, IrcColours::Mirc99);
    CHECK(irc == irc::joinLines(irc::encodeCanvas(irc::sentCanvas(clip::shownCanvas(b, true), true, Target::Irc))));
    CHECK(clip::textKind(irc) == clip::TextKind::Irc);
    // The encoder sends a space on a colour as a full block in that colour.
    const CellBlock r = clip::readText(irc, Pen{});
    REQUIRE(r.width == 3);
    REQUIRE(r.height == 2);
    CHECK(r.at(2, 1).ch == Glyph(U'\u2588'));
    CHECK(r.at(2, 1).fg == Color::indexed(Cyan));
    CellBlock want = readBack(b);
    want.at(2, 1) = r.at(2, 1);
    CHECK(r == want);
}

TEST_CASE("ANSI text is a UTF-8 .ans with SAUCE and reads back as the cells") {
    const CellBlock b = sample();
    const std::string ans = clip::ansiText(b, true);
    REQUIRE(ans.find("\x1b[") != std::string::npos);
    CHECK(ans.find("SAUCE00") != std::string::npos);
    CHECK(clip::textKind(ans) == clip::TextKind::Ansi);
    CHECK(clip::readText(ans, Pen{}) == readBack(b));
}
