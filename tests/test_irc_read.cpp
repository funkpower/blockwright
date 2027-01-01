// Opening IRC text (irc::readIrcText, PLAN §8 IRC text): the golden IRC
// output reads back to cells that export as the same bytes, each code reads
// as specified, wide and clustered glyphs read as the UTF-8 .ans reader lays
// them, what the cells can't keep is listed, and the edge cases (an empty
// file, blank lines, a line past the width cap) give the documented result.

#include "util.h"

#include "blockwright/ansi.h"
#include "blockwright/glyph.h"
#include "blockwright/irc.h"
#include "blockwright/irc_read.h"
#include "blockwright/irc_view.h"
#include "blockwright/palette.h"
#include "blockwright/width.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <new>
#include <optional>
#include <random>
#include <string>
#include <vector>

// test_project.cpp's allocation hooks: while `largestAllocation` is not 0,
// an allocation on this thread of more bytes than it throws
// std::bad_alloc; while `allocations` is 0 or more, each allocation on this
// thread counts in it.
namespace bwtest {
extern thread_local std::size_t largestAllocation;
extern thread_local long allocations;
}

using namespace bw;
using namespace bwtest;
namespace fs = std::filesystem;

namespace {

Color rgbOf(std::uint8_t mirc) {
    const std::uint32_t v = irc::kMircRgb[mirc];
    return Color::fromRgb(Rgb{std::uint8_t(v >> 16), std::uint8_t(v >> 8), std::uint8_t(v)});
}

const Color kGrey = Color::indexed(Grey);
const Color kBlack = Color::indexed(Black);

Cell cell(char32_t ch, Color fg, Color bg, std::uint8_t attrs = 0) {
    Cell c;
    c.ch = Glyph(ch);
    c.fg = fg;
    c.bg = bg;
    c.attrs = attrs;
    return c;
}

// Row 0 of `text` read, as many cells as the line has.
std::vector<Cell> row0(const std::string& text) {
    const AnsiDocument doc = irc::readIrcText(text);
    std::vector<Cell> out;
    for (int x = 0; x < doc.canvas.width(); ++x)
        out.push_back(doc.canvas.at(x, 0));
    return out;
}

} // namespace

TEST_CASE("every golden IRC file reads back to cells export --irc writes byte for byte", "[irc][read]") {
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(dataDir() / "golden-irc"))
        if (e.path().extension() == ".txt")
            files.push_back(e.path());
    std::sort(files.begin(), files.end());
    REQUIRE(files.size() >= 12);
    for (const fs::path& f : files) {
        DYNAMIC_SECTION(f.filename().string()) {
            const std::string text = readFile(f);
            const AnsiDocument doc = irc::readIrcText(text);
            CHECK_FALSE(doc.readLoss.lossy());
            CHECK(doc.encoding == TextEncoding::Utf8);
            CHECK(doc.ice);
            const std::vector<std::string> lines = irc::exportCanvas(doc.canvas);
            const std::string back = irc::joinLines(lines);
            if (back != text) {
                // the first line that differs, so a failure names it
                std::size_t pos = 0;
                for (std::size_t i = 0; i < lines.size(); ++i) {
                    const std::size_t end = text.find('\n', pos);
                    const std::string want = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
                    pos = end == std::string::npos ? text.size() : end + 1;
                    INFO("line " << i + 1);
                    CHECK(lines[i] == want);
                    if (lines[i] != want)
                        break;
                }
            }
            CHECK(back == text);
        }
    }
}

TEST_CASE("colour codes read as palette colours, mIRC RGB and the client's own", "[irc][read]") {
    SECTION("0-15 are the palette colours of the same name") {
        // ^C4,2 is light red on blue; ^C0,1 white on black; ^C15,14 grey on dark grey
        const auto r = row0("\x03" "4,2A\x03" "0,1B\x03" "15,14C");
        REQUIRE(r.size() == 3);
        CHECK(r[0] == cell(U'A', Color::indexed(LightRed), Color::indexed(Blue)));
        CHECK(r[1] == cell(U'B', Color::indexed(White), kBlack));
        CHECK(r[2] == cell(U'C', kGrey, Color::indexed(DarkGrey)));
    }
    SECTION("16-98 are their exact RGB") {
        const auto r = row0("\x03" "16,98A\x03" "52,77B");
        REQUIRE(r.size() == 2);
        CHECK(r[0] == cell(U'A', rgbOf(16), rgbOf(98)));
        // 52 shares its RGB with 4, and still reads as RGB, not the palette's
        CHECK(r[1] == cell(U'B', rgbOf(52), rgbOf(77)));
        CHECK_FALSE(r[1].fg.isIndexed());
    }
    SECTION("^C with only a foreground keeps the background") {
        const auto r = row0("\x03" "3,6A\x03" "8B");
        REQUIRE(r.size() == 2);
        CHECK(r[1] == cell(U'B', Color::indexed(Yellow), Color::indexed(Magenta)));
    }
    SECTION("^C alone resets the colours to the client's own: grey on black") {
        const auto r = row0("\x03" "4,2A\x03" "B");
        REQUIRE(r.size() == 2);
        CHECK(r[1] == cell(U'B', kGrey, kBlack));
    }
    SECTION("no colour, and 99, are the client's own") {
        const auto r = row0("A\x03" "99,99B\x03" "4,99C");
        REQUIRE(r.size() == 3);
        CHECK(r[0] == cell(U'A', kGrey, kBlack));
        CHECK(r[1] == cell(U'B', kGrey, kBlack));
        CHECK(r[2] == cell(U'C', Color::indexed(LightRed), kBlack));
    }
    SECTION("^O resets colours and formatting") {
        const auto r = row0("\x03" "4,2\x02\x1d" "A\x0f" "B");
        REQUIRE(r.size() == 2);
        CHECK(r[0] == cell(U'A', Color::indexed(LightRed), Color::indexed(Blue), attr::Bold | attr::Italic));
        CHECK(r[1] == cell(U'B', kGrey, kBlack));
    }
    SECTION("a comma not followed by a digit is text") {
        const auto r = row0("\x03" "4,A");
        REQUIRE(r.size() == 2);
        CHECK(r[0] == cell(U',', Color::indexed(LightRed), kBlack));
        CHECK(r[1] == cell(U'A', Color::indexed(LightRed), kBlack));
    }
}

TEST_CASE("reverse, strikethrough, monospace and ^D are listed as losses, and the text after reads", "[irc][read]") {
    SECTION("reverse swaps the colours as a client shows them") {
        const AnsiDocument doc = irc::readIrcText("ok\n\x03" "4,2A\x16" "B\x16" "C\n");
        CHECK(doc.canvas.at(0, 1) == cell(U'A', Color::indexed(LightRed), Color::indexed(Blue)));
        CHECK(doc.canvas.at(1, 1) == cell(U'B', Color::indexed(Blue), Color::indexed(LightRed)));
        CHECK(doc.canvas.at(2, 1) == cell(U'C', Color::indexed(LightRed), Color::indexed(Blue)));
        CHECK(doc.readLoss.irc.reverse.count == 2);
        CHECK(doc.readLoss.irc.reverse.line == 2);
        CHECK(irc::readNotes(doc.readLoss) ==
              std::vector<std::string>{"2 reverse codes (^V) read as their colours swapped, the first on line 2"});
    }
    SECTION("reverse in the client's own colours shows them swapped, and ^O ends it") {
        const AnsiDocument doc = irc::readIrcText("a\x16" "b\x0f" "c\x03" "4\x16" "d");
        CHECK(doc.canvas.at(0, 0) == cell(U'a', kGrey, kBlack));
        CHECK(doc.canvas.at(1, 0) == cell(U'b', kBlack, kGrey));
        CHECK(doc.canvas.at(2, 0) == cell(U'c', kGrey, kBlack));
        // a foreground set and the background the client's: each kept as itself
        CHECK(doc.canvas.at(3, 0) == cell(U'd', kBlack, Color::indexed(LightRed)));
        CHECK(doc.readLoss.irc.reverse.count == 2);
    }
    SECTION("strikethrough and monospace are dropped") {
        const AnsiDocument doc = irc::readIrcText("\x1e" "AB\x1e\x11" "C");
        CHECK(doc.canvas.width() == 3);
        CHECK(doc.canvas.at(0, 0) == cell(U'A', kGrey, kBlack));
        CHECK(doc.canvas.at(2, 0) == cell(U'C', kGrey, kBlack));
        CHECK(doc.readLoss.irc.strike.count == 2);
        CHECK(doc.readLoss.irc.monospace.count == 1);
        CHECK(irc::readNotes(doc.readLoss) ==
              std::vector<std::string>{"2 strikethrough codes (^^) dropped, the first on line 1",
                                       "1 monospace code (^Q) dropped, on line 1"});
    }
    SECTION("^D and its hex colours are dropped, the colours before kept") {
        const AnsiDocument doc = irc::readIrcText("\x03" "4,2A\x04" "ff0000,00FF00B\x04" "C\x04" "12z");
        REQUIRE(doc.canvas.width() == 6);
        CHECK(doc.canvas.at(1, 0) == cell(U'B', Color::indexed(LightRed), Color::indexed(Blue)));
        CHECK(doc.canvas.at(2, 0).ch == Glyph(U'C'));
        // two hex digits are not a colour: they are text
        CHECK(doc.canvas.at(3, 0).ch == Glyph(U'1'));
        CHECK(doc.readLoss.irc.hexColour.count == 3);
    }
    SECTION("a byte that isn't UTF-8 is one U+FFFD") {
        const AnsiDocument doc = irc::readIrcText("A\xFF" "B");
        REQUIRE(doc.canvas.width() == 3);
        CHECK(doc.canvas.at(1, 0).ch == Glyph(U'�'));
        CHECK(doc.canvas.at(2, 0).ch == Glyph(U'B'));
        CHECK(doc.readLoss.irc.badUtf8.count == 1);
    }
}

TEST_CASE("empty text, blank lines and a line past the width cap read as documented", "[irc][read]") {
    SECTION("empty: one blank row of the default width") {
        const AnsiDocument doc = irc::readIrcText("");
        CHECK(doc.canvas.width() == Canvas::kDefaultWidth);
        CHECK(doc.canvas.height() == 1);
        CHECK(doc.canvas.at(0, 0) == Cell{});
        CHECK_FALSE(doc.readLoss.lossy());
    }
    SECTION("only blank lines: a blank row each, the default width") {
        const AnsiDocument doc = irc::readIrcText("\n\r\n\n");
        CHECK(doc.canvas.width() == Canvas::kDefaultWidth);
        CHECK(doc.canvas.height() == 3);
        CHECK_FALSE(doc.readLoss.lossy());
    }
    SECTION("CR LF endings and a byte order mark are dropped; short lines end in blanks") {
        const AnsiDocument doc = irc::readIrcText("\xEF\xBB\xBF" "AB\r\nC\r\n");
        CHECK(doc.canvas.width() == 2);
        CHECK(doc.canvas.height() == 2);
        CHECK(doc.canvas.at(0, 0).ch == Glyph(U'A'));
        CHECK(doc.canvas.at(1, 1) == Cell{});
    }
    SECTION("a line past the cap is cut, a pair across it leaving a space") {
        std::string line(std::size_t(kMaxColumns - 1), 'x');
        line += "漢yz";
        const AnsiDocument doc = irc::readIrcText(line + "\nshort\n");
        CHECK(doc.canvas.width() == kMaxColumns);
        CHECK(doc.canvas.height() == 2);
        CHECK(doc.canvas.at(kMaxColumns - 2, 0).ch == Glyph(U'x'));
        CHECK(doc.canvas.at(kMaxColumns - 1, 0).ch == Glyph(U' '));
        CHECK(doc.readLoss.irc.clipped.count == 1);
        CHECK(doc.readLoss.irc.clipped.line == 1);
        CHECK(irc::readNotes(doc.readLoss) ==
              std::vector<std::string>{"1 line cut at " + std::to_string(kMaxColumns) + " columns, on line 1"});
    }
    SECTION("lines past the row cap are left out") {
        std::string text;
        for (int i = 0; i < kMaxRows + 2; ++i)
            text += "a\n";
        const AnsiDocument doc = irc::readIrcText(text);
        CHECK(doc.canvas.height() == kMaxRows);
        CHECK(doc.readLoss.irc.rows.count == 2);
        CHECK(doc.readLoss.irc.rows.line == kMaxRows + 1);
    }
}

TEST_CASE("IRC text is a .txt with a mIRC code and no ANSI escape", "[irc][read]") {
    CHECK(irc::looksLikeIrcText("\x03" "4hi"));
    CHECK(irc::looksLikeIrcText("bold \x02x\x02"));
    CHECK(irc::looksLikeIrcText("a\x0f"));
    CHECK_FALSE(irc::looksLikeIrcText("plain text\n"));
    CHECK_FALSE(irc::looksLikeIrcText("a\tb\n"));
    CHECK_FALSE(irc::looksLikeIrcText("\x1b[1;31m\xdb\xdb\x1b[0m hi\r\n"));
    // an escape wins over a code: an .ans that happens to hold ^C
    CHECK_FALSE(irc::looksLikeIrcText("\x03" "4\x1b[0m"));
    CHECK_FALSE(irc::looksLikeIrcText(""));
    // a SAUCE record's binary fields are not mIRC codes
    CHECK_FALSE(irc::looksLikeIrcText(std::string("ascii\r\n\x1a" "SAUCE00\x0f\x03\x1d", 17)));
    CHECK(irc::looksLikeIrcText(std::string("\x03" "4hi\r\n\x1a" "SAUCE00", 14)));
    // UTF-8 only: CP437's ♥ is ^C and its █ isn't UTF-8
    CHECK_FALSE(irc::looksLikeIrcText("\x03\xdb\xdb\x03 love\r\n"));
    CHECK_FALSE(irc::looksLikeIrcText("\x1e\x1f up and down \xc0\xaf"));
    CHECK(irc::looksLikeIrcText("\x03" "4\u2588\u2580\x0f\n"));
    CHECK(irc::looksLikeIrcText("\xEF\xBB\xBF\x02" "x"));
}

TEST_CASE("IRC text stops at the EOF marker: a SAUCE record is not a row", "[irc][read]") {
    std::string sauce = "SAUCE00";
    sauce += "Title \x03" "4x\x02y";
    sauce.resize(128, ' ');
    const std::string text = "\x03" "4red\x0f\r\n\x03" "9,2green\x0f\r\n\x1a" + sauce;
    const AnsiDocument doc = irc::readIrcText(text);
    REQUIRE(doc.canvas.height() == 2);
    CHECK(doc.canvas.at(0, 0).ch == Glyph(U'r'));
    CHECK(doc.canvas.at(0, 1).ch == Glyph(U'g'));
    for (int y = 0; y < doc.canvas.height(); ++y)
        for (int x = 0; x < doc.canvas.width(); ++x) {
            const char32_t ch = doc.canvas.at(x, y).ch.codePointOr(0);
            CHECK(ch != U'S');
            CHECK(ch != U'\x1a');
        }
}
