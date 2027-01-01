// Reading a UTF-8 .ans into pairs and clusters (#334 slice 6, PLAN §16,
// Reading), what the read reports it dropped, and the lint rules for glyphs
// whose width or order a client may not agree on.
#include "util.h"

#include "blockwright/ansi.h"
#include "blockwright/glyph.h"
#include "blockwright/lint_rules.h"
#include "blockwright/width.h"

#include "../cli/loss.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

using namespace bw;

namespace {

AnsiDocument utf8(std::string_view bytes, int width = 80, std::size_t poolCap = ClusterPool::kLossyCap) {
    ParseOptions o;
    o.defaultWidth = width;
    o.encoding = TextEncoding::Utf8;
    o.poolCap = poolCap;
    return parseAnsi(bytes, o);
}

// A cell's code points, base first; none for the continuation.
std::u32string cps(const AnsiDocument& d, int x, int y) {
    const GlyphCodePoints g = codePoints(d.canvas.at(x, y).ch);
    return {g.begin(), g.end()};
}

bool continuation(const AnsiDocument& d, int x, int y) { return d.canvas.at(x, y).ch.isContinuation(); }

bool has(const std::string& s, std::string_view part) { return s.find(part) != std::string::npos; }

} // namespace

TEST_CASE("a wide cluster reads as a lead and its continuation", "[utf8][wide-read]") {
    SECTION("a family emoji at column 0: leads at 0, 2 and 4") {
        // U+1F468 ZWJ U+1F469 ZWJ U+1F467: three wide code points, each
        // ZWJ joining the one before it
        const AnsiDocument d = utf8("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7!");
        CHECK(cps(d, 0, 0) == U"\U0001F468\u200D");
        CHECK(continuation(d, 1, 0));
        CHECK(cps(d, 2, 0) == U"\U0001F469\u200D");
        CHECK(continuation(d, 3, 0));
        CHECK(cps(d, 4, 0) == U"\U0001F467");
        CHECK(continuation(d, 5, 0));
        CHECK(cps(d, 6, 0) == U"!");
        CHECK_FALSE(d.readLoss.lossy());
    }
    SECTION("the continuation takes the lead's colours") {
        const AnsiDocument d = utf8("\x1b[1;33;44m\xE4\xB8\xAD");
        CHECK(d.canvas.at(1, 0).fg == d.canvas.at(0, 0).fg);
        CHECK(d.canvas.at(1, 0).bg == d.canvas.at(0, 0).bg);
    }
    SECTION("at the last column it wraps first, as xterm does") {
        const AnsiDocument d = utf8("abcd\xE4\xB8\xAD" "e", 5);
        CHECK(cps(d, 3, 0) == U"d");
        CHECK(d.canvas.at(4, 0).ch == Glyph(U' '));  // left as it was
        CHECK(cps(d, 0, 1) == U"中");
        CHECK(continuation(d, 1, 1));
        CHECK(cps(d, 2, 1) == U"e");
    }
    SECTION("filling the row exactly, it doesn't wrap early") {
        const AnsiDocument d = utf8("abc\xE4\xB8\xAD" "e", 5);
        CHECK(cps(d, 3, 0) == U"中");
        CHECK(continuation(d, 4, 0));
        CHECK(cps(d, 0, 1) == U"e");
    }
    SECTION("on a one-column canvas: U+FFFD, which takes the marks after it") {
        const AnsiDocument d = utf8("\xE4\xB8\xAD\xCC\x81" "a", 1);
        CHECK(cps(d, 0, 0) == U"\uFFFD\u0301");
        CHECK(cps(d, 0, 1) == U"a");
    }
    SECTION("writing over half a pair breaks it into spaces") {
        const AnsiDocument right = utf8("\xE4\xB8\xAD\x1b[1Dx");
        CHECK(right.canvas.at(0, 0).ch == Glyph(U' '));
        CHECK(cps(right, 1, 0) == U"x");
        const AnsiDocument left = utf8("\xE4\xB8\xAD\x1b[2Dx");
        CHECK(cps(left, 0, 0) == U"x");
        CHECK(left.canvas.at(1, 0).ch == Glyph(U' '));
    }
}

TEST_CASE("a zero-width code point joins the last cluster unless the cursor moved since", "[utf8][wide-read]") {
    SECTION("at the start of the file: a cell of its own") {
        const AnsiDocument d = utf8("\xCC\x81" "a");
        CHECK(cps(d, 0, 0) == U"\u0301");
        CHECK(cps(d, 1, 0) == U"a");
    }
    SECTION("after a cursor move: a cell of its own") {
        const AnsiDocument d = utf8("a\x1b[C\xCC\x81");
        CHECK(cps(d, 0, 0) == U"a");
        CHECK(cps(d, 2, 0) == U"\u0301");
    }
    SECTION("after CR or LF: a cell of its own") {
        const AnsiDocument lf = utf8("a\r\n\xCC\x81");
        CHECK(cps(lf, 0, 0) == U"a");
        CHECK(cps(lf, 0, 1) == U"\u0301");
        // CR leaves the cursor where it is, as libansilove does, but ends
        // the cluster as a terminal's CR would
        const AnsiDocument cr = utf8("ab\r\xCC\x81");
        CHECK(cps(cr, 1, 0) == U"b");
        CHECK(cps(cr, 2, 0) == U"\u0301");
    }
    SECTION("after a C1 control, U+2028 or U+2029: a cell of its own") {
        for (const std::string sep : {"\xC2\x85", "\xE2\x80\xA8", "\xE2\x80\xA9"}) {
            CAPTURE(sep);
            const AnsiDocument d = utf8("a" + sep + "\xCC\x81");
            CHECK(cps(d, 0, 0) == U"a");
            CHECK(cps(d, 2, 0) == U"\u0301");
        }
    }
    SECTION("after SGR: it joins") {
        const AnsiDocument d = utf8("a\x1b[31m\xCC\x81\x1b[0;1m\xCC\x82" "b");
        CHECK(cps(d, 0, 0) == U"a\u0301\u0302");
        CHECK(cps(d, 1, 0) == U"b");
    }
    SECTION("a ZWJ joins like a mark") {
        const AnsiDocument d = utf8("e\xCC\x81\xE2\x80\x8D");
        CHECK(cps(d, 0, 0) == U"e\u0301\u200D");
    }
}

TEST_CASE("a UTF-8 .ans with pairs and clusters round-trips byte for byte", "[utf8][wide-read]") {
    // pairs, clusters on narrow and wide bases, a wide glyph at the last
    // column's wrap, colours on all of them
    const std::string art = "\x1b[1;33;44m\xE4\xB8\xAD" "e\xCC\x81\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9"
                            "\x1b[0;31m\xE2\x9D\xA4\xEF\xB8\x8F\xE2\x96\x91\xE2\x96\x88xyzvw\xE4\xB8\xAD\r\n"
                            "\x1b[0;32m\xCC\x81\xF0\x9F\x87\xBA\xF0\x9F\x87\xB8 a\xCC\x81\xCC\x82\xCC\x83\r\n";
    const AnsiDocument first = utf8(art, 16);
    const AnsiOutput out = writeAnsi(first, TextEncoding::Utf8);
    REQUIRE(out.unwritable.empty());
    const AnsiDocument second = parseAnsi(out.bytes);
    CHECK(second.encoding == TextEncoding::Utf8);
    CHECK(second.canvas == first.canvas);
    CHECK_FALSE(second.readLoss.lossy());
    CHECK(writeAnsi(second, TextEncoding::Utf8).bytes == out.bytes);
    // every glyph's bytes are written as they were read
    for (const std::string_view g : {"\xE4\xB8\xAD", "e\xCC\x81", "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9",
                                     "\xE2\x9D\xA4\xEF\xB8\x8F", "a\xCC\x81\xCC\x82\xCC\x83"})
        CHECK(has(out.bytes, g));
    SECTION("except the marks past 16") {
        std::string many = "a";
        for (int i = 0; i < 20; ++i)
            many += "\xCC\x81";
        const AnsiDocument d = utf8(many);
        const AnsiOutput lossy = writeAnsi(d, TextEncoding::Utf8);
        std::string kept = "a";
        for (int i = 0; i < 15; ++i)
            kept += "\xCC\x81";
        CHECK(has(lossy.bytes, kept + "\x1b"));
        CHECK_FALSE(has(lossy.bytes, kept + "\xCC\x81"));
        CHECK(parseAnsi(lossy.bytes).canvas == d.canvas);
    }
}

TEST_CASE("saving lone wide cells and lone marks as UTF-8 then reopening keeps every row's columns",
          "[utf8][wide-read]") {
    // lone wide cells mid-row, in the last column and as a cluster's base,
    // lone marks mid-row and after a pair, next to pairs and clusters the
    // writer keeps; nothing grows, wraps or moves
    AnsiDocument d;
    d.canvas = Canvas(8, 3);
    const auto put = [&](int x, int y, Glyph g) { d.canvas.at(x, y).ch = g; };
    const char32_t heartCps[] = {U'❤', U'️'}, thumbCps[] = {U'\U0001F44D', U'\U0001F3FD'},
                   marksCps[] = {U'́', U'̂'};
    const Glyph heart = *clusterPool().intern(heartCps, PoolCap::Uncapped);
    const Glyph thumb = *clusterPool().intern(thumbCps, PoolCap::Uncapped);
    const Glyph marks = *clusterPool().intern(marksCps, PoolCap::Uncapped);
    // row 0: a 中 b 😀 c d e 한   (lone wide at 1, 3 and the last column)
    const char32_t row0[] = {U'a', U'中', U'b', U'\U0001F600', U'c', U'd', U'e', U'한'};
    for (int x = 0; x < 8; ++x)
        put(x, 0, row0[x]);
    // row 1: 中 | U+0301 x 👍🏽(lone) ❤️ U+0301+U+0302, then a blank the trim drops
    put(0, 1, U'中');
    put(1, 1, Glyph::continuation());
    put(2, 1, U'́');
    put(3, 1, U'x');
    put(4, 1, thumb);
    put(5, 1, heart);
    put(6, 1, marks);
    // row 2: U+0301 at column 0 after a line break, then a pair and a lone wide
    put(0, 2, U'́');
    put(1, 2, U'ｗ');
    put(2, 2, Glyph::continuation());
    put(3, 2, U'ｗ');
    const AnsiOutput out = writeAnsi(d, TextEncoding::Utf8);
    std::vector<std::pair<int, int>> lost;
    for (const Unwritable& u : out.unwritable) {
        CHECK((u.loss == Loss::LoneWide || u.loss == Loss::LoneMark));
        lost.emplace_back(u.x, u.y);
    }
    CHECK(lost == std::vector<std::pair<int, int>>{{1, 0}, {3, 0}, {7, 0}, {2, 1}, {4, 1}, {6, 1}, {3, 2}});
    const AnsiDocument back = parseAnsi(out.bytes);
    REQUIRE(back.encoding == TextEncoding::Utf8);
    CHECK(back.canvas.width() == 8);
    CHECK(back.canvas.height() == 3);
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 8; ++x) {
            INFO(x << "," << y);
            const bool wasLost = std::find(lost.begin(), lost.end(), std::pair{x, y}) != lost.end();
            CHECK(back.canvas.at(x, y).ch == (wasLost ? Glyph(U'?') : d.canvas.at(x, y).ch));
        }
    // and a second save loses nothing more
    CHECK(writeAnsi(back, TextEncoding::Utf8).unwritable.empty());
}
