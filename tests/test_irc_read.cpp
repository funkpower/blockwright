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

TEST_CASE("every piece and golden .ans exported to IRC reads back to cells that write it again", "[irc][read]") {
    std::vector<fs::path> files;
    for (const char* dir : {"pieces", "golden"})
        for (const auto& e : fs::directory_iterator(dataDir() / dir))
            if (e.path().extension() == ".ans")
                files.push_back(e.path());
    std::sort(files.begin(), files.end());
    REQUIRE(files.size() >= 15);
    for (const fs::path& f : files) {
        DYNAMIC_SECTION(f.parent_path().filename().string() << "/" << f.filename().string()) {
            const std::vector<std::string> first = irc::exportCanvas(parseAnsi(readFile(f)).canvas);
            const std::string text = irc::joinLines(first);
            const AnsiDocument doc = irc::readIrcText(text);
            CHECK_FALSE(doc.readLoss.lossy());
            const std::vector<std::string> again = irc::exportCanvas(doc.canvas);
            REQUIRE(again.size() == first.size());
            for (std::size_t i = 0; i < first.size(); ++i) {
                INFO("line " << i + 1);
                CHECK(again[i] == first[i]);
            }
        }
    }
}

TEST_CASE("trailing spaces sent on mIRC black read as the margin idiom and write again", "[irc][read]") {
    SECTION("^C4,1 then three spaces before ^O: the last reads as a black █") {
        const std::string line = "\x03" "4,1▄   \x0f";
        const auto r = row0(line);
        REQUIRE(r.size() == 4);
        CHECK(r[0] == cell(U'▄', Color::indexed(LightRed), kBlack));
        CHECK(r[1] == cell(U' ', Color::indexed(LightRed), kBlack));
        CHECK(r[2] == cell(U' ', Color::indexed(LightRed), kBlack));
        CHECK(r[3] == cell(U'█', kBlack, kBlack));
        CHECK(irc::joinLines(irc::exportCanvas(irc::readIrcText(line + "\n").canvas)) == line + "\n");
    }
    SECTION("at the line's end, without ^O: written again with its ^O") {
        const std::string line = "\x03" "4,1▄  ";
        const auto r = row0(line);
        REQUIRE(r.size() == 3);
        CHECK(r[2] == cell(U'█', kBlack, kBlack));
        CHECK(irc::joinLines(irc::exportCanvas(irc::readIrcText(line + "\n").canvas)) == line + "\x0f\n");
    }
    SECTION("the margin cells the encoder wrote from an .ans row ending on a black █") {
        std::vector<Cell> cells{cell(U'▄', Color::indexed(LightRed), kBlack), cell(U' ', kGrey, kBlack),
                                cell(U' ', kGrey, kBlack), cell(U'█', kBlack, kBlack)};
        const std::string line = irc::encodeRow(cells);
        CHECK(line.ends_with("   \x0f"));
        CHECK(irc::joinLines(irc::exportCanvas(irc::readIrcText(line + "\n").canvas)) == line + "\n");
    }
    SECTION("plain spaces with no ^C: the client's own background, still trimmed") {
        const auto r = row0("x   ");
        REQUIRE(r.size() == 4);
        CHECK(r[3] == cell(U' ', kGrey, kBlack));
        const std::vector<Cell> x{cell(U'x', kGrey, kBlack)};
        CHECK(irc::joinLines(irc::exportCanvas(irc::readIrcText("x   \n").canvas)) == irc::encodeRow(x) + "\n");
    }
    SECTION("spaces after ^O, or on ^C99 or ^C alone, are the client's own: no margin") {
        for (const std::string line : {"\x03" "4,1▄\x0f   ", "\x03" "4,99▄   ", "\x03" "4,1▄\x03   "}) {
            INFO(line);
            const auto r = row0(line);
            REQUIRE(r.size() == 4);
            CHECK(r[3].ch == Glyph(U' '));
        }
    }
    SECTION("a margin sent on mIRC 1 before trailing spaces in the client's own: the last sent cell") {
        const auto r = row0("\x03" "4,1▄ \x0f  ");
        REQUIRE(r.size() == 4);
        CHECK(r[1] == cell(U'█', kBlack, kBlack));
        CHECK(r[2].ch == Glyph(U' '));
        CHECK(r[3].ch == Glyph(U' '));
    }
    SECTION("an underlined space, which the encoder keeps, is left as it was") {
        const auto r = row0("\x03" "4,1▄ \x1f \x1f");
        REQUIRE(r.size() == 3);
        CHECK(r[1] == cell(U' ', Color::indexed(LightRed), kBlack));
        CHECK(r[2] == cell(U' ', Color::indexed(LightRed), kBlack, attr::Underline));
    }
}

TEST_CASE("a run of like half blocks turns as one to write its line again", "[irc][read]") {
    // mIRC 15 on 14 is grey on dark grey: the .ans way puts the bright one in
    // the foreground, ▐ in dark grey on grey, and turning one cell of the run
    // alone writes a longer line, so the run turns back as one
    const Color grey = Color::indexed(Grey), dark = Color::indexed(DarkGrey);
    SECTION("▌▌▌▌ in grey on dark grey") {
        std::vector<Cell> cells{cell(U'x', Color::indexed(Green), Color::indexed(Blue))};
        for (int k = 0; k < 4; ++k)
            cells.push_back(cell(U'▌', grey, dark));
        cells.push_back(cell(U' ', Color::indexed(Magenta), Color::indexed(Magenta)));
        cells.push_back(cell(U'y', Color::indexed(White), Color::indexed(Brown)));
        const std::string line = irc::encodeRow(cells);
        CHECK(line.find("\x03" "15,14▌▌▌▌") != std::string::npos);
        CHECK(irc::joinLines(irc::exportCanvas(irc::readIrcText(line + "\n").canvas)) == line + "\n");
    }
    SECTION("▐▐▐▐ in dark grey on grey") {
        std::vector<Cell> cells{cell(U'x', Color::indexed(Green), Color::indexed(Blue))};
        for (int k = 0; k < 4; ++k)
            cells.push_back(cell(U'▐', dark, grey));
        cells.push_back(cell(U' ', Color::indexed(Magenta), Color::indexed(Magenta)));
        cells.push_back(cell(U'y', Color::indexed(White), Color::indexed(Brown)));
        const std::string line = irc::encodeRow(cells);
        CHECK(irc::joinLines(irc::exportCanvas(irc::readIrcText(line + "\n").canvas)) == line + "\n");
    }
}

TEST_CASE("a line the search can't match keeps every half block the .ans way", "[irc][read]") {
    // mIRC 15 on 14 is grey on dark grey, a bright background; the .ans way
    // is ▐ in dark grey on grey. A stray bare ^C and a missing ^O cost a
    // byte each, so the encoding is the line's length but never the line.
    const Color grey = Color::indexed(Grey), dark = Color::indexed(DarkGrey);
    const auto brightBackgrounds = [](const Canvas& c) {
        int n = 0;
        for (int y = 0; y < c.height(); ++y)
            for (int x = 0; x < c.width(); ++x) {
                const Cell& k = c.at(x, y);
                if ((k.ch == Glyph(U'▌') || k.ch == Glyph(U'▐') || k.ch == Glyph(U'▀') || k.ch == Glyph(U'▄')) &&
                    k.bg.isIndexed() && k.bg.index >= 8)
                    ++n;
            }
        return n;
    };
    SECTION("one line") {
        const std::string line = "\x03" "15,14▌\x03\x03" "4,1x ";
        const AnsiDocument doc = irc::readIrcText(line + "\n");
        const std::vector<std::string> out = irc::exportCanvas(doc.canvas);
        REQUIRE(out.size() == 1);
        CHECK(out[0].size() == line.size());
        CHECK(out[0] != line);
        CHECK(doc.canvas.at(0, 0) == cell(U'▐', dark, grey));
        CHECK(brightBackgrounds(doc.canvas) == 0);
    }
    SECTION("many lines, between lines the encoder wrote") {
        std::string unmatched;
        for (int k = 0; k < 32; ++k)
            unmatched += "\x03" "4,1x\x03" "15,14▌";
        unmatched += "\x03\x03" "4,1x ";
        std::vector<Cell> cells{cell(U'x', Color::indexed(Green), Color::indexed(Blue))};
        for (int k = 0; k < 4; ++k)
            cells.push_back(cell(U'▌', grey, dark));
        cells.push_back(cell(U'y', Color::indexed(White), Color::indexed(Brown)));
        const std::string written = irc::encodeRow(cells);
        const std::string text = unmatched + "\n" + written + "\n" + unmatched + "\n" + unmatched + "\n" + written +
                                 "\n" + unmatched + "\n";
        const AnsiDocument doc = irc::readIrcText(text);
        const std::vector<std::string> out = irc::exportCanvas(doc.canvas);
        REQUIRE(out.size() == 6);
        for (int y : {0, 2, 3, 5}) {
            INFO("line " << y);
            CHECK(out[std::size_t(y)].size() == unmatched.size());
            CHECK(out[std::size_t(y)] != unmatched);
            for (int x = 1; x < 64; x += 2)
                CHECK(doc.canvas.at(x, y) == cell(U'▐', dark, grey));
        }
        // the lines the encoder wrote write again, each keeping the one bright
        // background it needs: the run's last cell, by whose way the encoder
        // writes the run (the others go back the .ans way)
        CHECK(out[1] == written);
        CHECK(out[4] == written);
        CHECK(brightBackgrounds(doc.canvas) == 2);
        for (int y : {1, 4}) {
            INFO("line " << y);
            CHECK(doc.canvas.at(4, y) == cell(U'▌', grey, dark));
            for (int x = 1; x < 4; ++x)
                CHECK(doc.canvas.at(x, y) == cell(U'▐', dark, grey));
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

TEST_CASE("bold, italic and underline toggle the cells' attributes", "[irc][read]") {
    const auto r = row0("\x02" "A\x1d" "B\x1f" "C\x02" "D\x1d\x1f" "E");
    REQUIRE(r.size() == 5);
    CHECK(r[0].attrs == attr::Bold);
    CHECK(r[1].attrs == (attr::Bold | attr::Italic));
    CHECK(r[2].attrs == (attr::Bold | attr::Italic | attr::Underline));
    CHECK(r[3].attrs == (attr::Italic | attr::Underline));
    CHECK(r[4].attrs == 0);
}

TEST_CASE("a wide glyph reads as a pair and a combining cluster as one cell", "[irc][read][wide]") {
    // 漢 is wide; e U+0301 one cell
    const AnsiDocument doc = irc::readIrcText("\x03" "4,2漢e\xCC\x81x\n");
    REQUIRE(doc.canvas.width() == 4);
    REQUIRE(doc.canvas.height() == 1);
    CHECK(doc.canvas.at(0, 0).ch == Glyph(U'漢'));
    CHECK(doc.canvas.at(1, 0).ch.isContinuation());
    CHECK(doc.canvas.at(1, 0).fg == Color::indexed(LightRed));
    CHECK(doc.canvas.at(1, 0).bg == Color::indexed(Blue));
    const GlyphCodePoints e = codePoints(doc.canvas.at(2, 0).ch);
    CHECK(std::u32string(e.begin(), e.end()) == U"é");
    CHECK(doc.canvas.at(3, 0).ch == Glyph(U'x'));
    CHECK_FALSE(doc.readLoss.lossy());
}

TEST_CASE("a half block reads the way an .ans draws it, or the way that writes its line again", "[irc][read]") {
    SECTION("a bright colour goes in the foreground") {
        // ▀ in black over light red: ▄ in light red over black
        const auto r = row0("\x03" "1,4\u2580");
        REQUIRE(r.size() == 1);
        CHECK(r[0] == cell(U'\u2584', Color::indexed(LightRed), kBlack));
    }
    SECTION("either way: a line the encoder wrote writes back as it was read") {
        // four half blocks in two low colours, each way round, every mix
        for (int mix = 0; mix < 16; ++mix) {
            std::vector<Cell> cells;
            for (int k = 0; k < 4; ++k) {
                const bool up = (mix >> k) & 1;
                const Color a = Color::indexed(k % 2 ? Blue : Black), b = Color::indexed(k % 2 ? Black : Green);
                cells.push_back(up ? cell(U'\u2580', a, b) : cell(U'\u2584', b, a));
            }
            cells.push_back(cell(U'x', Color::indexed(Green), kBlack));
            const std::string line = irc::encodeRow(cells);
            INFO("mix " << mix);
            const AnsiDocument doc = irc::readIrcText(line + "\n");
            CHECK(irc::joinLines(irc::exportCanvas(doc.canvas)) == line + "\n");
        }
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

TEST_CASE("marks past a cluster's cap and a full pool are counted", "[irc][read][wide]") {
    std::string many = "\ne";
    for (int i = 0; i < kMaxClusterCodePoints + 2; ++i)
        many += "\xCC\x81";
    const AnsiDocument doc = irc::readIrcText(many);
    CHECK(doc.readLoss.marksDropped == 3);
    CHECK(doc.readLoss.markClusters == 1);
    CHECK(doc.readLoss.markX == 0);
    CHECK(doc.readLoss.markY == 1);

    irc::TextReadOptions low;
    low.poolCap = clusterPool().size();
    const AnsiDocument refused = irc::readIrcText("a\xCC\x82\xCC\x83\xCC\x84" "b", low);
    CHECK(refused.readLoss.poolRefused == 1);
    CHECK(refused.canvas.at(0, 0).ch == Glyph(U'a'));
}

TEST_CASE("only a .txt or .irc name is IRC text to the app", "[irc][read]") {
    CHECK(irc::isIrcTextName("piece.txt"));
    CHECK(irc::isIrcTextName("dir/PIECE.TXT"));
    CHECK(irc::isIrcTextName("piece.irc"));
    CHECK(irc::isIrcTextName("dir/PIECE.Irc"));
    CHECK_FALSE(irc::isIrcTextName("piece.irc.ans"));
    CHECK_FALSE(irc::isIrcTextName("irc"));
    CHECK_FALSE(irc::isIrcTextName("piece.ans"));
    CHECK_FALSE(irc::isIrcTextName("txt"));
    CHECK_FALSE(irc::isIrcTextName("piece.txt.ans"));
}

TEST_CASE("blank IRC text is newlines, CRs and a BOM", "[irc][read]") {
    CHECK(irc::isBlankIrcText(""));
    CHECK(irc::isBlankIrcText("\n"));
    CHECK(irc::isBlankIrcText("\r\n\r\n"));
    CHECK(irc::isBlankIrcText("\xEF\xBB\xBF"));
    CHECK(irc::isBlankIrcText("\xEF\xBB\xBF\r\n"));
    CHECK_FALSE(irc::isBlankIrcText(" "));
    CHECK_FALSE(irc::isBlankIrcText("a\n"));
}

TEST_CASE("the half-block search stops at the document's budget", "[irc][read]") {
    // Lines with the encoder's length but not its bytes (#563 review): 396
    // half blocks in low colours either way, then a bold italic X whose ^B
    // ^] are swapped. Every one used to search all 64 tries, 65 encodings of
    // the row, minutes for a few thousand lines.
    std::mt19937 rng(1);
    std::string text;
    constexpr int kLines = 1000;
    for (int y = 0; y < kLines; ++y) {
        std::vector<Cell> cells;
        for (int x = 0; x < 396; ++x)
            cells.push_back(cell(rng() % 2 ? U'\u2580' : U'\u2584', Color::indexed(std::uint8_t(rng() % 7)),
                                 Color::indexed(std::uint8_t(rng() % 7))));
        cells.push_back(cell(U'X', Color::indexed(Green), kBlack, attr::Bold | attr::Italic));
        std::string line = irc::encodeRow(cells);
        auto p = line.rfind("\x02\x1d");
        if (p == std::string::npos)
            p = line.rfind("\x1d\x02");
        REQUIRE(p != std::string::npos);
        std::swap(line[p], line[p + 1]);
        text += line + "\n";
    }
    SECTION("one such line searches far past what a line of art needs") {
        std::size_t used = 0;
        irc::TextReadOptions opts;
        opts.settleUsed = &used;
        (void)irc::readIrcText(text.substr(0, text.find('\n') + 1), opts);
        CHECK(used > 30 * 397);
    }
    SECTION("the whole file encodes no more cells than the budget") {
        std::size_t used = 0;
        irc::TextReadOptions opts;
        opts.settleUsed = &used;
        const AnsiDocument doc = irc::readIrcText(text, opts);
        CHECK(used <= irc::kSettleBudget);
        REQUIRE(doc.canvas.height() == kLines);
        const Cell& last = doc.canvas.at(396, kLines - 1);
        CHECK(last.ch == Glyph(U'X'));
        CHECK(last.attrs == (attr::Bold | attr::Italic));
    }
    SECTION("past the budget the half blocks keep the .ans way and the picture") {
        irc::TextReadOptions none;
        std::size_t used = 1;
        none.settleBudget = 0;
        none.settleUsed = &used;
        const std::string line = text.substr(0, text.find('\n') + 1);
        const AnsiDocument cheap = irc::readIrcText(line, none);
        CHECK(used == 0);
        const AnsiDocument searched = irc::readIrcText(line);
        REQUIRE(cheap.canvas.width() == searched.canvas.width());
        for (int x = 0; x < cheap.canvas.width(); ++x) {
            INFO("x " << x);
            const Cell& a = cheap.canvas.at(x, 0);
            const Cell& b = searched.canvas.at(x, 0);
            // the same cell, or the other half block in the swapped colours
            const bool same = a == b;
            const bool turned = a.ch != b.ch && a.fg == b.bg && a.bg == b.fg;
            CHECK((same || turned));
        }
    }
    SECTION("a line the encoder wrote needs the search, which a budget of nothing skips") {
        int differ = 0;
        for (int y = 0; y < 50; ++y) {
            std::vector<Cell> cells;
            for (int x = 0; x < 24; ++x)
                cells.push_back(cell(rng() % 2 ? U'\u2580' : U'\u2584', Color::indexed(std::uint8_t(rng() % 7)),
                                     Color::indexed(std::uint8_t(rng() % 7))));
            // two colours at the end, so the line ends in no blank the export trims
            cells.back().bg = Color::indexed(std::uint8_t((cells.back().fg.index + 1) % 7));
            const std::string line = irc::encodeRow(cells) + "\n";
            INFO("row " << y);
            CHECK(irc::joinLines(irc::exportCanvas(irc::readIrcText(line).canvas)) == line);
            irc::TextReadOptions none;
            none.settleBudget = 0;
            if (irc::joinLines(irc::exportCanvas(irc::readIrcText(line, none).canvas)) != line)
                ++differ;
        }
        CHECK(differ > 0);
    }
}

TEST_CASE("a long line is decoded only up to the cell past the cap", "[irc][read]") {
    SECTION("decodeLine stops where a cell would start past maxCells") {
        irc::DecodeOptions opts;
        opts.maxCells = std::size_t(kMaxColumns) + 1;
        CHECK(irc::decodeLine(std::string(1'000'000, 'a'), opts).size() == std::size_t(kMaxColumns) + 1);
        opts.maxCells = 3;
        CHECK(irc::decodeLine("a\u6f22\u6f22", opts).size() == 3);
        // a pair started on the last cell ends one past it
        CHECK(irc::decodeLine("aa\u6f22b", opts).size() == 4);
        opts.maxCells = 0;
        CHECK(irc::decodeLine(std::string(1000, 'a'), opts).size() == 1000);
    }
    SECTION("a line of several MB is cut, and the lines after it read") {
        const std::string text = std::string(8u << 20, 'A') + "\nB\n";
        const AnsiDocument doc = irc::readIrcText(text);
        CHECK(doc.canvas.width() == kMaxColumns);
        REQUIRE(doc.canvas.height() == 2);
        CHECK(doc.canvas.at(kMaxColumns - 1, 0).ch == Glyph(U'A'));
        CHECK(doc.canvas.at(0, 1).ch == Glyph(U'B'));
        CHECK(doc.readLoss.irc.clipped.count == 1);
        CHECK(doc.readLoss.irc.clipped.line == 1);
    }
    SECTION("codes that fill more than the first scan before any cell are read whole") {
        std::string line;
        for (int i = 0; i < 100'000; ++i)
            line += "\x02\x02";
        line += "\x03" "4,2xy\x16z";
        const AnsiDocument doc = irc::readIrcText(line + "\n");
        REQUIRE(doc.canvas.width() == 3);
        CHECK(doc.canvas.at(0, 0) == cell(U'x', Color::indexed(LightRed), Color::indexed(Blue)));
        CHECK(doc.canvas.at(2, 0) == cell(U'z', Color::indexed(Blue), Color::indexed(LightRed)));
        CHECK(doc.readLoss.irc.reverse.count == 1);
        CHECK(doc.readLoss.irc.clipped.count == 0);
    }
}

TEST_CASE("a TAB reads as spaces to the next stop and other control bytes are dropped and listed", "[irc][read]") {
    SECTION("ESC, BEL and BS are dropped; the TAB is a space to column 8") {
        const AnsiDocument doc = irc::readIrcText("A\x1b[31mB\x07" "C\tD\x08" "E\n");
        std::string got;
        for (int x = 0; x < doc.canvas.width(); ++x)
            got += char(doc.canvas.at(x, 0).ch.codePointOr(U'?'));
        CHECK(got == "A[31mBC DE");
        CHECK(doc.readLoss.irc.control.count == 3);
        CHECK(doc.readLoss.irc.control.line == 1);
        CHECK(doc.readLoss.lossy());
        CHECK(irc::readNotes(doc.readLoss) == std::vector<std::string>{"3 control bytes dropped, the first on line 1"});
    }
    SECTION("NUL, DEL and a CR inside a line are dropped") {
        const AnsiDocument doc = irc::readIrcText(std::string("a\0b\x7f" "c\rd\r\n", 9));
        REQUIRE(doc.canvas.width() == 4);
        CHECK(doc.canvas.at(3, 0).ch == Glyph(U'd'));
        CHECK(doc.readLoss.irc.control.count == 3);
    }
    SECTION("a TAB's spaces take its colours, and a TAB is no loss") {
        const AnsiDocument doc = irc::readIrcText("\x03" "4,2ab\tc\n\tz\n");
        REQUIRE(doc.canvas.width() == 9);
        for (int x = 2; x < 8; ++x)
            CHECK(doc.canvas.at(x, 0) == cell(U' ', Color::indexed(LightRed), Color::indexed(Blue)));
        CHECK(doc.canvas.at(8, 0).ch == Glyph(U'c'));
        CHECK(doc.canvas.at(8, 1).ch == Glyph(U'z'));
        CHECK_FALSE(doc.readLoss.lossy());
    }    SECTION("a TAB's spaces on mIRC 1 count as sent there: the margin █ is the line's last cell") {
        const AnsiDocument doc = irc::readIrcText("\x03" "0,1 x \t\n");
        REQUIRE(doc.canvas.width() == 8);
        for (int x = 2; x < 7; ++x)
            CHECK(doc.canvas.at(x, 0).ch == Glyph(U' '));
        CHECK(doc.canvas.at(7, 0) == cell(U'█', kBlack, kBlack));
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

namespace {

// `text` read with no allocation larger than the text itself, and the
// allocations it made; nothing if one was larger. A line's memory is then
// its own bytes once more at most, however many codes or marks it holds.
std::optional<AnsiDocument> readBounded(const std::string& text, long& count) {
    struct Hooks {
        Hooks(std::size_t cap) {
            largestAllocation = cap;
            allocations = 0;
        }
        ~Hooks() {
            largestAllocation = 0;
            allocations = -1;
        }
    };
    std::optional<AnsiDocument> doc;
    {
        Hooks hooks(text.size());
        try {
            doc = irc::readIrcText(text);
        } catch (const std::bad_alloc&) {
        }
        count = allocations;
    }
    return doc;
}

// The allocations one read of a line may make, whatever its length: the
// scans, the cells, the row and the document.
constexpr long kReadAllocations = 200;

} // namespace

TEST_CASE("a run of ^V or ^O codes reads in memory bounded by the line", "[irc][read]") {
    long count = 0;
    SECTION("^V: an odd run reverses, an even one doesn't") {
        const auto odd = readBounded(std::string(100'001, '\x16') + "A\n", count);
        REQUIRE(odd);
        REQUIRE(odd->canvas.width() == 1);
        CHECK(odd->canvas.at(0, 0) == cell(U'A', kBlack, kGrey));
        CHECK(odd->readLoss.irc.reverse.count == 100'001);
        CHECK(count <= kReadAllocations);
        const auto even = readBounded(std::string(100'000, '\x16') + "A\n", count);
        REQUIRE(even);
        CHECK(even->canvas.at(0, 0) == cell(U'A', kGrey, kBlack));
        CHECK(count <= kReadAllocations);
    }
    SECTION("^O: reverse off, and off again after a ^V") {
        const auto off = readBounded(std::string(100'000, '\x0f') + "A\n", count);
        REQUIRE(off);
        REQUIRE(off->canvas.width() == 1);
        CHECK(off->canvas.at(0, 0) == cell(U'A', kGrey, kBlack));
        CHECK(count <= kReadAllocations);
        const auto on =
            readBounded("a\x16" "b" + std::string(100'000, '\x0f') + "\x16" "c\x0f\x16\x16" "d\n", count);
        REQUIRE(on);
        REQUIRE(on->canvas.width() == 4);
        CHECK(on->canvas.at(0, 0) == cell(U'a', kGrey, kBlack));
        CHECK(on->canvas.at(1, 0) == cell(U'b', kBlack, kGrey));
        CHECK(on->canvas.at(2, 0) == cell(U'c', kBlack, kGrey));
        CHECK(on->canvas.at(3, 0) == cell(U'd', kGrey, kBlack));
        CHECK(count <= kReadAllocations);
    }
    SECTION("colour and format codes between them") {
        std::string line;
        for (int i = 0; i < 50'000; ++i)
            line += "\x03" "4\x16\x02\x02\x0f\x03" "3,1\x16\x03" "12,7";
        line += "x";
        const auto doc = readBounded(line + "\n", count);
        REQUIRE(doc);
        REQUIRE(doc->canvas.width() == 1);
        const Color seven = Color::indexed(irc::paletteOfMirc(7)), twelve = Color::indexed(irc::paletteOfMirc(12));
        CHECK(doc->canvas.at(0, 0) == cell(U'x', seven, twelve));
        CHECK(count <= kReadAllocations);
    }
    SECTION("a ^V ends a ^C's colours, as a client reads it") {
        const auto m = [](std::uint8_t n) { return Color::indexed(irc::paletteOfMirc(n)); };
        const AnsiDocument doc = irc::readIrcText("\x03" "4,2a\x03" "3,\x16" "5\x03" "7\x16" "1\n");
        REQUIRE(doc.canvas.width() == 4);
        CHECK(doc.canvas.at(1, 0) == cell(U',', m(3), m(2)));
        CHECK(doc.canvas.at(2, 0) == cell(U'5', m(2), m(3)));
        CHECK(doc.canvas.at(3, 0) == cell(U'1', m(7), m(2)));
    }
    SECTION("cells and ^V alternating past the cells a row keeps") {
        std::string line;
        for (int i = 0; i < 200'000; ++i)
            line += "x\x16";
        const auto doc = readBounded(line + "\n", count);
        REQUIRE(doc);
        REQUIRE(doc->canvas.width() == kMaxColumns);
        for (int x = 0; x < kMaxColumns; ++x)
            CHECK(doc->canvas.at(x, 0).fg == (x % 2 ? kBlack : kGrey));
        CHECK(count <= kReadAllocations);
    }
    SECTION("a zero-width mark between ^V codes: one cell, the line's bytes once") {
        // a combining acute and a zero-width space each join the cell
        // before, so the line is one cell scanned to its end
        for (const std::string mark : {"\xcc\x81", "\xe2\x80\x8b"}) {
            INFO("mark " << (mark.size() == 2 ? "U+0301" : "U+200B"));
            for (const int odd : {0, 1}) {
                std::string line = "a";
                const int n = 1'000'000 + odd;
                line.reserve(1 + std::size_t(n) * (mark.size() + 1) + 1);
                for (int i = 0; i < n; ++i)
                    (line += mark) += '\x16';
                line += '\n';
                const auto doc = readBounded(line, count);
                REQUIRE(doc);
                REQUIRE(doc->canvas.width() == 1);
                REQUIRE(doc->canvas.height() == 1);
                // the mark joins a, written before any ^V: never reversed
                CHECK(doc->canvas.at(0, 0).fg == kGrey);
                CHECK(doc->canvas.at(0, 0).bg == kBlack);
                CHECK(doc->readLoss.irc.reverse.count == n);
                CHECK(count <= kReadAllocations);
            }
        }
    }
}

TEST_CASE("a mark after ^V joins the cell before and doesn't reverse it", "[irc][read]") {
    SECTION("in the client's own colours") {
        const AnsiDocument d = irc::readIrcText("a\x16\xcc\x81" "b\n");
        REQUIRE(d.canvas.width() == 2);
        const GlyphCodePoints a = codePoints(d.canvas.at(0, 0).ch);
        CHECK(std::u32string(a.begin(), a.end()) == U"a\u0301");
        CHECK(d.canvas.at(0, 0).fg == kGrey);
        CHECK(d.canvas.at(0, 0).bg == kBlack);
        CHECK(d.canvas.at(1, 0) == cell(U'b', kBlack, kGrey));
    }
    SECTION("in colours set by ^C") {
        const AnsiDocument d = irc::readIrcText("\x03" "04,01a\x16\xcc\x81" "b\n");
        REQUIRE(d.canvas.width() == 2);
        CHECK(d.canvas.at(0, 0).fg == Color::indexed(LightRed));
        CHECK(d.canvas.at(0, 0).bg == kBlack);
        CHECK(d.canvas.at(1, 0) == cell(U'b', kBlack, Color::indexed(LightRed)));
    }
    SECTION("decodeLine marks the cell written under ^V, not the one a mark after it joins") {
        const std::vector<irc::ShownCell> shown = irc::decodeLine("a\x16\xcc\x81" "b\x0f" "c");
        REQUIRE(shown.size() == 3);
        CHECK_FALSE(shown[0].reversed);
        CHECK(shown[1].reversed);
        CHECK_FALSE(shown[2].reversed);
    }
}

namespace {

// What a cell's mIRC colour (0-98, or the client's own) reads as.
Color mircColour(std::uint8_t n, bool background) {
    if (n == irc::kClientColour)
        return background ? kBlack : kGrey;
    return n < 16 ? Color::indexed(irc::paletteOfMirc(n)) : rgbOf(n);
}

} // namespace

TEST_CASE("reverse reads as a client shows it, whatever codes and marks lie between", "[irc][read]") {
    const std::vector<std::string> tokens = {
        "x",    "y",      "5",      ",",      "\u00e9", "\u0301", "\u6f22", "\x16", "\x16", "\x16",
        "\x02", "\x1d", "\x03" "1", "\x03" "12", "\x03" "3,", "\x03" "7,4", "\x0f\x03" "4,2", "\x11"};
    std::mt19937 rng(563);
    for (int round = 0; round < 3000; ++round) {
        // Every other line sets no colour first: its cells take the
        // client's own until a ^C, and reverse there shows only in which
        // way round they are.
        const bool set = round % 4 < 2;
        std::string line = set ? "\x03" "4,2" : "";
        const int n = round % 50 == 0 ? 1200 : int(rng() % 60);
        for (int i = 0; i < n; ++i)
            line += tokens[rng() % tokens.size()];
        const AnsiDocument doc = irc::readIrcText(line);
        const std::vector<irc::ShownCell> want = irc::decodeLine(line);
        if (want.empty())
            continue;
        INFO("round " << round);
        REQUIRE(doc.canvas.width() == int(std::min<std::size_t>(want.size(), kMaxColumns)));
        if (set) {
            // A client's own reading of ^V, decodeLine's, as the oracle: with
            // a colour always set, swapping before or after the colours are
            // taken is the same.
            for (int x = 0; x < doc.canvas.width(); ++x) {
                const irc::MircCell& w = want[std::size_t(x)].cell;
                REQUIRE(w.fg != irc::kClientColour);
                REQUIRE(w.bg != irc::kClientColour);
                const Cell& got = doc.canvas.at(x, 0);
                INFO("cell " << x);
                CHECK(got.fg == mircColour(w.fg, false));
                CHECK(got.bg == mircColour(w.bg, true));
            }
            continue;
        }
        // Which cells a client reverses, found without decodeLine's own
        // record of it: the line after colours that no token turns back to
        // the client's (two digits each, so nothing after joins them), read
        // with its ^V and with ^Q, a code that does nothing, in their place.
        // The cells are the same; a cell whose colours differ was reversed.
        std::string quiet = line;
        std::replace(quiet.begin(), quiet.end(), '\x16', '\x11');
        const std::vector<irc::ShownCell> lit = irc::decodeLine("\x03" "04,02" + line);
        const std::vector<irc::ShownCell> litQuiet = irc::decodeLine("\x03" "04,02" + quiet);
        const std::vector<irc::ShownCell> plain = irc::decodeLine(quiet);
        REQUIRE(lit.size() == want.size());
        REQUIRE(litQuiet.size() == want.size());
        REQUIRE(plain.size() == want.size());
        for (int x = 0; x < doc.canvas.width(); ++x) {
            INFO("cell " << x);
            const irc::MircCell &on = lit[std::size_t(x)].cell, &off = litQuiet[std::size_t(x)].cell;
            REQUIRE(off.fg != irc::kClientColour);
            REQUIRE(off.bg != irc::kClientColour);
            REQUIRE(off.fg != off.bg);
            const bool reversed = on.fg != off.fg;
            if (reversed) {
                REQUIRE(on.fg == off.bg);
                REQUIRE(on.bg == off.fg);
            } else {
                REQUIRE(on.bg == off.bg);
            }
            const irc::MircCell& w = plain[std::size_t(x)].cell;
            Color fg = mircColour(w.fg, false), bg = mircColour(w.bg, true);
            if (reversed)
                std::swap(fg, bg);
            const Cell& got = doc.canvas.at(x, 0);
            CHECK(got.fg == fg);
            CHECK(got.bg == bg);
        }
    }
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
