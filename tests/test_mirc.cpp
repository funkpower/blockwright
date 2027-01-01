// mIRC colours and the row encoder (mirc.h).

#include "blockwright/irc.h"
#include "blockwright/mirc.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <optional>
#include <tuple>

using namespace bw;
using irc::MircCell;

namespace {

std::vector<MircCell> cells(std::initializer_list<MircCell> spec) { return spec; }

// A cell as a client draws it; nullopt is the client's default colour.
struct Drawn {
    char32_t ch;
    std::optional<int> fg, bg;
};

std::vector<char32_t> codePoints(const std::string& s) {
    std::vector<char32_t> out;
    for (size_t i = 0; i < s.size();) {
        const auto b = static_cast<unsigned char>(s[i]);
        const int n = b < 0x80 ? 1 : b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4;
        char32_t cp = n == 1 ? b : b & (0x3f >> (n - 1));
        for (int k = 1; k < n; ++k)
            cp = cp << 6 | (static_cast<unsigned char>(s[i + k]) & 0x3f);
        out.push_back(cp);
        i += n;
    }
    return out;
}

// The cells an IRC line draws, reading colour codes as clients do and
// skipping other formatting.
std::vector<Drawn> decode(const std::string& line) {
    const std::vector<char32_t> c = codePoints(line);
    const auto digit = [&](size_t i) { return i < c.size() && c[i] >= U'0' && c[i] <= U'9'; };
    const auto digits = [&](size_t& i) {
        std::optional<int> n;
        for (int k = 0; k < 2 && digit(i); ++k, ++i)
            n = n.value_or(0) * 10 + int(c[i] - U'0');
        return n;
    };
    const auto colour = [](std::optional<int> n) { return n && *n < 99 ? n : std::nullopt; };
    std::optional<int> fg, bg;
    std::vector<Drawn> out;
    for (size_t i = 0; i < c.size();) {
        switch (c[i]) {
        case U'\x03':
            ++i;
            if (const auto f = digits(i)) {
                fg = colour(f);
                if (i + 1 < c.size() && c[i] == U',' && digit(i + 1)) {
                    ++i;
                    bg = colour(digits(i));
                }
            } else {
                fg = bg = std::nullopt;
            }
            break;
        case U'\x0f':
            fg = bg = std::nullopt;
            ++i;
            break;
        case U'\x02':
        case U'\x11':
        case U'\x16':
        case U'\x1d':
        case U'\x1e':
        case U'\x1f': ++i; break;
        default: out.push_back({c[i++], fg, bg});
        }
    }
    return out;
}

// How a cell looks, so two drawings of it compare equal: (kind, glyph,
// colours).
using Look = std::tuple<int, char32_t, std::optional<int>, std::optional<int>>;

Look look(char32_t ch, std::optional<int> fg, std::optional<int> bg) {
    enum { Solid, Half, Split, Glyph };
    const auto two = [](int kind, std::optional<int> a, std::optional<int> b) {
        return a == b ? Look{Solid, 0, a, {}} : Look{kind, 0, a, b};
    };
    if (ch == U' ' || ch == U' ')
        return {Solid, 0, bg, {}};
    if (ch == U'█' || (fg == bg && fg))
        return {Solid, 0, fg, {}};
    switch (ch) {
    case U'▀': return two(Half, fg, bg);
    case U'▄': return two(Half, bg, fg);
    case U'▌': return two(Split, fg, bg);
    case U'▐': return two(Split, bg, fg);
    default: return {Glyph, ch, fg, bg};
    }
}

void sameLook(const std::vector<MircCell>& row, const std::string& line) {
    INFO(line);
    const std::vector<Drawn> got = decode(line);
    REQUIRE(got.size() == row.size());
    for (size_t i = 0; i < row.size(); ++i) {
        INFO("cell " << i);
        CHECK(look(row[i].ch.codePoint().value(), row[i].fg, row[i].bg) == look(got[i].ch, got[i].fg, got[i].bg));
    }
}

} // namespace

TEST_CASE("encodeMircRow writes one digit unless a digit follows") {
    const auto row = cells({{U'a', 4, 1}, {U'7', 9, 1}});
    const std::string line = irc::encodeMircRow(row);
    CHECK(line == "\x03" "4,1a\x03" "097");
    sameLook(row, line);
}

TEST_CASE("encodeMircRow keeps a comma after a colour from reading as a background") {
    const auto row = cells({{U'a', 4, 1}, {U',', 9, 1}});
    sameLook(row, irc::encodeMircRow(row));
    // where repeating the background is longer, ^B^B ends the number
    const auto wide = cells({{U'a', 4, 12}, {U',', 9, 12}});
    const std::string line = irc::encodeMircRow(wide);
    CHECK(line == "\x03" "4,12a\x03" "9\x02\x02,");
    sameLook(wide, line);
}

TEST_CASE("encodeMircRow keeps a trailing space's background") {
    const auto row = cells({{U'x', 4, 2}, {U' ', 0, 2}});
    const std::string line = irc::encodeMircRow(row);
    CHECK((line.ends_with(' ') || line.ends_with("█") || line.ends_with('\x0f')));
    sameLook(row, line);
}

TEST_CASE("encodeMircRow keeps every entry within six bytes of the best") {
    // the cheapest line goes through an entry three bytes behind after the
    // second cell (13 against 16), so a slack under three loses it; the
    // six-byte bound itself is pinned by the withinSlack checks
    CHECK(irc::encodeMircRow(cells({{U'▀', 1, 10}, {U'▀', 4, 10}, {U',', 10, 4}})) ==
          "\x03" "1,10▀\x03" "10,4▄,");
}
