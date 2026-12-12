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

TEST_CASE("plain text is the glyphs, rows joined, trailing blanks trimmed") {
    CHECK(clip::plainText(sample(), true) == "Ab\nxy");

    CellBlock b(4, 3);
    for (Cell& c : b.cells)
        c = transparentCell();
    b.at(0, 0) = cell(U'\x01');  // CP437 ☺
    b.at(1, 0) = cell(U'▀');
    b.at(3, 0) = cell(U'z');
    b.at(0, 1) = cell(U'\0');
    b.at(1, 1) = cell(U'\u0085');  // a C1 control
    b.at(2, 2) = cell(U'é');
    CHECK(clip::plainText(b, true) == "☺▀ z\n ?\n  é");
}

TEST_CASE("plain text of a pixel layer's block shows its pixels as half blocks") {
    CellBlock b(2, 1);
    b.pixelLayer = true;
    b.at(0, 0) = pixelLayerCell({Red, Blue});
    b.at(1, 0) = pixelLayerCell({std::nullopt, Green});
    const Canvas shown = clip::shownCanvas(b, true);
    CHECK(shown.at(0, 0) == pixelCellOnCells(b.at(0, 0), true));
    CHECK_FALSE(shown.at(1, 0).transparent);
    CHECK_FALSE(shown.at(1, 0).ch == U' ');
    std::string text;
    appendUtf8(text, *shown.at(0, 0).ch.codePoint());
    appendUtf8(text, *shown.at(1, 0).ch.codePoint());
    CHECK(clip::plainText(b, true) == text);
}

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

TEST_CASE("plain clipboard text pastes as glyphs in the pen's colours") {
    Pen pen;
    pen.fg = Color::indexed(Yellow);
    pen.bg = Color::indexed(Blue);
    CHECK(clip::textKind("hi  \n x") == clip::TextKind::Plain);
    const CellBlock b = clip::readText("hi  \n x\n\n", pen);
    REQUIRE(b.width == 2);
    REQUIRE(b.height == 2);
    Cell h = cell(U'h', Yellow, Blue), i = cell(U'i', Yellow, Blue);
    CHECK(b.at(0, 0) == h);
    CHECK(b.at(1, 0) == i);
    // a space before a glyph is written in the pen's colours
    CHECK(b.at(0, 1) == cell(U' ', Yellow, Blue));
    CHECK(b.at(1, 1) == cell(U'x', Yellow, Blue));

    // trailing spaces are holes
    const CellBlock t = clip::readText("ab\nc", pen);
    REQUIRE(t.width == 2);
    CHECK(t.at(1, 1).transparent);
}

TEST_CASE("mIRC codes and ANSI escapes in clipboard text keep their colours") {
    Pen pen;
    pen.fg = Color::indexed(Yellow);
    const CellBlock irc = clip::readText("\x03" "04,02ab", pen);
    REQUIRE(irc.width == 2);
    CHECK(irc.at(0, 0).fg == Color::indexed(irc::paletteOfMirc(4)));
    CHECK(irc.at(0, 0).bg == Color::indexed(irc::paletteOfMirc(2)));

    const CellBlock ans = clip::readText("\x1b[0;31;44mab\x1b[0m", pen);
    REQUIRE(ans.width == 2);
    CHECK(ans.at(1, 0) == cell(U'b', Red, Blue));
}

TEST_CASE("clipboard text with nothing to paste is an empty block") {
    CHECK(clip::readText("", Pen{}).empty());
    CHECK(clip::readText("   \n\t\n", Pen{}).empty());
    CHECK(clip::readText("\x1b[0m", Pen{}).empty());
}

TEST_CASE("ANSI clipboard text keeps a line wider than 80 columns") {
    const std::string text = "\x1b[31m" + std::string(120, 'a') + "\n\x1b[32mxy";
    const CellBlock b = clip::readText(text, Pen{});
    CHECK(b.width == 120);
    CHECK(b.height == 2);
    CHECK(clip::plainText(b, true) == std::string(120, 'a') + "\nxy");
}

TEST_CASE("readText reports what the caps cut") {
    std::vector<std::string> cuts;
    clip::readText(std::string(500, 'a') + "\nb", Pen{}, std::nullopt, &cuts);
    REQUIRE(cuts.size() == 1);
    CHECK(cuts[0].find("cut at 400 columns") != std::string::npos);

    std::string tall;
    for (int i = 0; i < kMaxRows + 3; ++i)
        tall += "x\n";
    cuts.clear();
    const CellBlock b = clip::readText(tall, Pen{}, std::nullopt, &cuts);
    CHECK(b.height == kMaxRows);
    REQUIRE(cuts.size() == 1);
    CHECK(cuts[0].find("past row 5000") != std::string::npos);

    cuts.clear();
    clip::readText("\x1b[1B" + std::string(1, 'a'), Pen{}, std::nullopt, &cuts);
    CHECK(cuts.empty());
    clip::readText("ab\ncd", Pen{}, std::nullopt, &cuts);
    CHECK(cuts.empty());
}

TEST_CASE("an out-of-range SAUCE width isn't reported as the row cap") {
    for (std::uint16_t w : {std::uint16_t(513), std::uint16_t(65535)}) {
        Sauce s = Sauce::fresh(1, 1);
        s.tinfo1 = w;
        const std::string text = "\x1b[31mab" + encodeSauce(s, 7);
        std::vector<std::string> cuts;
        CHECK(clip::readText(text, Pen{}, std::nullopt, &cuts).empty());
        REQUIRE(cuts.size() == 1);
        CHECK(cuts[0].find("row 5000") == std::string::npos);
        CHECK(cuts[0].find("width " + std::to_string(w)) != std::string::npos);
    }
}

TEST_CASE("SGR-only ANSI text reads as blank with no cut note") {
    std::vector<std::string> cuts;
    CHECK(clip::readText("\x1b[0m\n", Pen{}, std::nullopt, &cuts).empty());
    CHECK(cuts.empty());
}

TEST_CASE("ANSI text drawing below the row cap says so") {
    std::vector<std::string> cuts;
    CHECK(clip::readText("\x1b[31m\x1b[6000Ba", Pen{}, std::nullopt, &cuts).empty());
    REQUIRE(cuts.size() == 1);
    CHECK(cuts[0].find("row 5000") != std::string::npos);
}

TEST_CASE("ANSI text wider than 400 columns says it was cut") {
    std::vector<std::string> cuts;
    clip::readText("\x1b[31m" + std::string(500, 'a') + "\nxy", Pen{}, std::nullopt, &cuts);
    REQUIRE(cuts.size() == 1);
    CHECK(cuts[0].find("cut at 400 columns") != std::string::npos);
    cuts.clear();
    clip::readText("\x1b[31m" + std::string(400, 'a') + "\nxy", Pen{}, std::nullopt, &cuts);
    CHECK(cuts.empty());
}

TEST_CASE("a SAUCE record isn't counted as part of a wide line") {
    const std::string art = "\x1b[31m" + std::string(320, 'a');
    std::vector<std::string> cuts;
    const CellBlock b = clip::readText(art + encodeSauce(Sauce::fresh(320, 1), std::uint32_t(art.size())), Pen{}, std::nullopt, &cuts);
    CHECK(b.width == 320);
    CHECK(cuts.empty());
}

TEST_CASE("an 80-column piece with SAUCE comments has no cut note") {
    const std::string art = "\x1b[31m" + std::string(80, 'a');
    Sauce s = Sauce::fresh(80, 1);
    s.comments = {"one", "two", "three", "four"};
    std::vector<std::string> cuts;
    const CellBlock b = clip::readText(art + encodeSauce(s, std::uint32_t(art.size())), Pen{}, std::nullopt, &cuts);
    CHECK(b.width == 80);
    CHECK(cuts.empty());
}
