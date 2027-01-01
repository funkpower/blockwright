// The .ans, XBIN and BIN writers on pairs and clusters (PLAN §16, Writing;
// slice 3). UTF-8 .ans writes a lead's code points and its continuation
// nothing; CP437 .ans, XBIN and BIN write a lead as '?' and its
// continuation as a space, compose a cluster to one CP437 byte where NFC
// has one, else write its base and list the marks dropped. Every writer
// has a case for a pair, a lone wide cell, a cluster that composes, one
// whose base has a byte, one whose base hasn't and a control. Nothing in
// the editor makes a pair or a cluster yet; these tests make them by hand.

#include "blockwright/ansi.h"
#include "blockwright/cp437.h"
#include "blockwright/edit.h"
#include "blockwright/glyph.h"
#include "blockwright/library.h"
#include "blockwright/lint_rules.h"
#include "blockwright/xbin.h"

#include <catch2/catch_test_macros.hpp>

#include <QList>
#include <QString>

#include <algorithm>
#include <map>
#include <string>
#include <tuple>
#include <vector>

using namespace bw;

namespace {

const Glyph kCont = Glyph::continuation();

Cell cell(Glyph ch, std::uint8_t fg = 7, std::uint8_t bg = 0) {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    return c;
}

AnsiDocument row(const std::vector<Cell>& cells) {
    AnsiDocument doc;
    doc.canvas = Canvas(int(cells.size()), 1);
    for (std::size_t x = 0; x < cells.size(); ++x)
        doc.canvas.at(int(x), 0) = cells[x];
    return doc;
}

Glyph cluster(std::vector<char32_t> cps) {
    const std::optional<Glyph> g = clusterPool().intern(cps, PoolCap::Capped);
    REQUIRE(g);
    REQUIRE(g->isCluster());
    return *g;
}

// An .ans's content: what comes before SAUCE's 0x1A, which no .ans content
// holds (SUB is a control code it can't write).
std::string content(const AnsiOutput& out) { return out.bytes.substr(0, out.bytes.find('\x1a')); }

// The glyph bytes of an uncompressed XBIN's or a BIN's cells, row by row:
// the first of each character/attribute pair after `header` bytes.
std::string cellGlyphs(const AnsiOutput& out, std::size_t header) {
    std::string s;
    const std::string body = out.bytes.substr(header, out.bytes.find("\x1aSAUCE") - header);
    for (std::size_t i = 0; i < body.size(); i += 2)
        s += body[i];
    return s;
}

struct Listed {
    int x;
    Loss loss;
    char32_t written;
    bool operator==(const Listed&) const = default;
};

std::vector<Listed> listed(const AnsiOutput& out) {
    std::vector<Listed> v;
    for (const Unwritable& u : out.unwritable)
        v.push_back({u.x, u.loss, u.written});
    return v;
}

} // namespace

TEST_CASE("CP437 .ans: a pair is '?' and a space in its colours, the lead listed as wide", "[wide][writers]") {
    const AnsiOutput out = writeAnsi(row({cell(U'中', 15, 1), cell(kCont, 15, 1), cell(U'A')}), TextEncoding::Cp437);
    CHECK(content(out) == "\x1b[0m\x1b[0;1;37;44m? \x1b[0;37;40mA\x1b[0m");
    CHECK(listed(out) == std::vector<Listed>{{0, Loss::Wide, U'?'}});
    CHECK(out.unwritable[0].ch == U'中');
}

TEST_CASE("CP437 .ans: a cluster whose NFC form is a CP437 glyph is that byte, and no loss", "[wide][writers]") {
    // e + U+0301 is é (0x82); E + U+0341, a mark NFC reads as U+0301, is É (0x90)
    const AnsiOutput out =
        writeAnsi(row({cell(cluster({U'e', 0x301})), cell(cluster({U'E', 0x341})), cell(U'x')}), TextEncoding::Cp437);
    CHECK(content(out) == "\x1b[0m\x1b[0;37;40m\x82\x90x\x1b[0m");
    CHECK(out.unwritable.empty());
}

TEST_CASE("CP437 .ans: columns hold across pairs and clusters", "[wide][writers]") {
    const Glyph e = cluster({U'e', 0x301}), heart = cluster({U'♥', 0xFE0F}), star = cluster({U'★', 0x301});
    const AnsiDocument doc = row({cell(U'中'), cell(kCont), cell(e), cell(heart), cell(star), cell(U'○'),
                                  cell(cluster({U'日', 0x301})), cell(kCont), cell(U'中'), cell(U'Z')});
    const AnsiOutput out = writeAnsi(doc, TextEncoding::Cp437);
    const Canvas back = parseAnsi(out.bytes, {.encoding = TextEncoding::Cp437}).canvas;
    REQUIRE(back.width() == 10);
    CHECK(back.at(9, 0).ch == U'Z');
    CHECK(back.at(2, 0).ch == U'é');
    CHECK(back.at(3, 0).ch == U'♥');
    std::vector<int> xs;
    for (const Unwritable& u : out.unwritable)
        xs.push_back(u.x);
    CHECK(xs == std::vector{0, 3, 4, 5, 6, 8});
}

TEST_CASE("XBIN and BIN: pairs and clusters as CP437 .ans writes them, control bytes kept", "[wide][writers]") {
    const Glyph heart = cluster({U'♥', 0xFE0F}), ring = cluster({U'○', 0x301});
    const AnsiDocument doc = row({cell(U'中', 15, 1), cell(kCont, 15, 1), cell(U'中'), cell(cluster({U'e', 0x301})),
                                  cell(heart), cell(cluster({U'★', 0x301})), cell(U'○'), cell(ring), cell(U'Z')});
    const std::vector<Listed> want{{0, Loss::Wide, U'?'},
                                   {2, Loss::NoCode, U'?'},
                                   {4, Loss::MarksDropped, U'♥'},
                                   {5, Loss::NoCode, U'?'},
                                   {7, Loss::MarksDropped, U'○'}};
    // an XBIN's header is 11 bytes without a palette or font
    for (const auto& [name, out, header] : {std::tuple{"xbin", writeXbin(doc, {.compress = false}), std::size_t(11)},
                                            std::tuple{"bin", writeBin(doc), std::size_t(0)}}) {
        INFO(name);
        CHECK(cellGlyphs(out, header).substr(0, 9) == std::string("? ?\x82\x03?\x09\x09Z", 9));
        CHECK(listed(out) == want);
    }
    // the continuation's attribute byte is its own: the lead's colours
    const AnsiOutput bin = writeBin(doc);
    CHECK(bin.bytes[1] == bin.bytes[3]);
}
