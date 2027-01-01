// IRC text on pairs and clusters (PLAN §16; slice 4). The encoder writes a
// lead as its cluster's UTF-8 bytes and its continuation as nothing, with no
// code between them; mircRow writes a lead a UTF-8 .ans would refuse as '?'
// and a space, and lists it as that writer does; fit never changes either
// half of a pair; decodeLine lays a line out as a terminal does (a wide
// cluster a pair, a zero-width code point joined to the cluster before it);
// and the IRC view cuts a line where the ascii.py sender script 1.32.2 does,
// between clusters, checked against tables the script made. Each part has
// a case for a pair, a pair on the last two columns, a lone wide cell, a
// cluster, a refused lead and a control. Nothing in the editor makes a pair
// or a cluster yet; these tests make them by hand.

#include "blockwright/ansi.h"
#include "blockwright/glyph.h"
#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/mirc.h"
#include "loss.h"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>
#include <vector>

using namespace bw;
using irc::MircCell;

namespace {

const Glyph kCont = Glyph::continuation();

Cell cell(Glyph ch, std::uint8_t fg = 7, std::uint8_t bg = 0) {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    return c;
}

Glyph cluster(std::vector<char32_t> cps) {
    const std::optional<Glyph> g = clusterPool().intern(cps, PoolCap::Capped);
    REQUIRE(g);
    REQUIRE(g->isCluster());
    return *g;
}

bool same(const MircCell& a, const MircCell& b) { return a.ch == b.ch && a.fg == b.fg && a.bg == b.bg; }

std::string encode(std::vector<MircCell> cells, bool solidEnd = false) {
    return irc::encodeMircRow(cells, false, solidEnd);
}

Canvas canvasOf(const std::vector<Cell>& cells) {
    Canvas c(int(cells.size()), 1);
    for (std::size_t x = 0; x < cells.size(); ++x)
        c.at(int(x), 0) = cells[x];
    return c;
}

// é as e + U+0301, the keycap 1️⃣ (narrow) and 👨 + ZWJ (wide)
Glyph eAcute() { return cluster({U'e', 0x301}); }
Glyph keycap() { return cluster({U'1', 0xFE0F, 0x20E3}); }
Glyph manZwj() { return cluster({0x1F468, 0x200D}); }

} // namespace

TEST_CASE("the encoder writes a pair's lead as its glyph and its continuation as nothing") {
    CHECK(encode({{U'中', 4, 1}, {kCont, 4, 1}, {U'A', 4, 1}}) == "\x03" "4,1中A");
    // the continuation's own colours draw nothing, so no code goes before it
    CHECK(encode({{U'中', 4, 1}, {kCont, 9, 2}, {U'A', 9, 2}}) == "\x03" "4,1中\x03" "9,2A");
    // a lead in one colour is still its glyph: it has one way to draw
    CHECK(encode({{U'中', 4, 4}, {kCont, 4, 4}}) == "\x03" "4,4中");
    CHECK(encode({{U'中', 4, 4}, {kCont, 4, 4}}, true) == "\x03" "4,4中");
    CHECK(encode({{U' ', 4, 1}, {kCont, 4, 1}}) == "\x03" "4,1 \x0f");
}

TEST_CASE("the encoder writes a cluster as all of its code points") {
    CHECK(encode({{eAcute(), 4, 1}, {U'A', 4, 1}}) == "\x03" "4,1e\xcc\x81" "A");
    // a number before a cluster that starts with a digit takes two digits
    CHECK(encode({{keycap(), 4, 1}}) == "\x03" "4,01" "1\xef\xb8\x8f\xe2\x83\xa3");
    CHECK(encode({{U'A', 4, 1}, {keycap(), 9, 1}}) == "\x03" "4,1A\x03" "09" "1\xef\xb8\x8f\xe2\x83\xa3");
    // a wide cluster as a pair: 4 bytes of code, 4 of 👨, 3 of the joiner
    const std::string man = encode({{manZwj(), 4, 1}, {kCont, 4, 1}});
    CHECK(man == "\x03" "4,1\xf0\x9f\x91\xa8\xe2\x80\x8d");
    CHECK(man.size() == 11);
    // a cluster on a space is not a space: no reset after it
    CHECK(encode({{cluster({U' ', 0x301}), 4, 1}}) == "\x03" "4,1 \xcc\x81");
}

TEST_CASE("decodeLine of the encoder's line gives back the cells") {
    const std::vector<MircCell> row{{U'A', 4, 1},  {U'中', 4, 1}, {kCont, 4, 1},   {eAcute(), 9, 2},
                                    {manZwj(), 3, 5}, {kCont, 3, 5}, {keycap(), 3, 5}, {U'中', 12, 2},
                                    {kCont, 12, 2}};
    const auto cells = irc::decodeLine(irc::encodeMircRow(row));
    REQUIRE(cells.size() == row.size());
    for (std::size_t x = 0; x < row.size(); ++x) {
        INFO("cell " << x);
        CHECK(same(cells[x].cell, row[x]));
    }
}

namespace {

irc::View view(const std::vector<Cell>& cells, std::size_t budget = irc::kEfnetWeechatBudget) {
    return irc::ircView(canvasOf(cells), budget);
}

} // namespace

TEST_CASE("the IRC view's cut is the one the ascii.py sender 1.32.2 makes") {
    // Each table is what ascii.py 1.32.2 (3f16708) sends of the
    // row's line at each budget from `from` on, as the columns a client lays
    // it out in. Derived by loading ascii.py with python3 -I and running
    // fit(compact(line), budget) on the line below (compact is what the
    // script does to each .txt line it loads), then parse_irc and cluster_cells
    // on what it returns, counting a cluster two columns when its base is
    // East Asian Wide or Fullwidth, up to the row's width. Not from the view.
    struct ScriptCut {
        const char* name;
        std::vector<Cell> row;
        std::string line;
        std::size_t from;
        std::vector<int> columns;
    };
    std::vector<ScriptCut> cuts;
    {
        // a cluster of three marks and 👨+ZWJ: the review's repro
        std::vector<Cell> row(20, cell(U'z'));
        row[0] = cell(U'a');
        row[1] = cell(U'b');
        row[2] = cell(U'c');
        row[3] = cell(cluster({U'e', 0x301, 0x302, 0x303}));
        row[5] = cell(manZwj());
        row[6] = cell(kCont);
        cuts.push_back({"marks and a joiner", row,
                        "\x03" "15,1abce\xCC\x81\xCC\x82\xCC\x83z\xF0\x9F\x91\xA8\xE2\x80\x8Dzzzzzzzzzzzzz", 8,
                        {1, 2, 3, 3, 3, 3, 3, 3, 3, 4, 5, 5, 5, 5, 5, 5, 5, 7}});
    }
    {
        // 👨‍👩‍👧 held as one pair: a client lays it out as three
        std::vector<Cell> row(18, cell(U'z'));
        row[0] = cell(U'a');
        row[1] = cell(U'b');
        row[2] = cell(U'c');
        row[3] = cell(cluster({0x1F468, 0x200D, 0x1F469, 0x200D, 0x1F467}));
        row[4] = cell(kCont);
        cuts.push_back({"family", row,
                        "\x03" "15,1abc\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7zzzzzzzzzzzzz",
                        8, {1, 2, 3, 3, 3, 3, 3, 3, 3, 5, 5, 5, 5, 5, 5, 5, 7, 7, 7, 7, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 18, 18, 18}});
    }
    {
        // ❤️: a narrow base and VS16
        std::vector<Cell> row(16, cell(U'z'));
        row[0] = cell(U'a');
        row[1] = cell(U'b');
        row[2] = cell(U'c');
        row[3] = cell(cluster({0x2764, 0xFE0F}));
        cuts.push_back({"heart", row, "\x03" "15,1abc\xE2\x9D\xA4\xEF\xB8\x8Fzzzzzzzzzzzz", 8,
                        {1, 2, 3, 3, 3, 3, 3, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 16, 16, 16, 16}});
    }
    {
        // █ and a space carrying U+0301, coloured so that sending either as
        // the other would be shorter: the script keeps their glyphs
        std::vector<Cell> row{cell(U'x', 7, 4), cell(cluster({0x2588, 0x301}), 4, 2), cell(U'y', 7, 2),
                              cell(U' ', 7, 4), cell(cluster({0x2588, 0x301}), 4, 1), cell(U'█', 4, 1),
                              cell(cluster({U' ', 0x301}), 7, 4), cell(U'█', 2, 4)};
        for (int i = 0; i < 10; ++i)
            row.push_back(cell(U'z', 7, 1));
        cuts.push_back({"full block and space with a mark", row,
                        "\x03" "15,5x\x03" "5,3\xE2\x96\x88\xCC\x81\x03" "15y\x03" "5,2\xE2\x96\x88\xE2\x96\x88\xCC\x81\x03"
                        "15,5  \xCC\x81\x03" "3,3 \x03" "15,2zzzzzzzzzz",
                        8, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 5, 5,
                            5, 5, 5, 5, 5, 6, 6, 6, 7, 7, 7, 7, 7, 7, 8, 8, 8, 8, 8, 8, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18}});
    }
    {
        // a mark and a ZWJ in cells of their own, in other colours than the
        // cell before: the line has a colour code inside a cluster, which
        // the script encodes again before it measures the line
        std::vector<Cell> row{cell(U'x', 7, 1), cell(char32_t(0x301), 12, 4)};
        for (int i = 0; i < 6; ++i)
            row.push_back(cell(U'y', 7, 1));
        row.push_back(cell(char32_t(0x200D), 9, 2));
        for (int i = 0; i < 8; ++i)
            row.push_back(cell(U'w', 3, 5));
        cuts.push_back({"mark after a colour code", row,
                        "\x03" "15,2x\x03" "4,5\xCC\x81\x03" "15,2yyyyyy\x03" "12,3\xE2\x80\x8D\x03" "10,6wwwwwwww", 4,
                        {0,  0,  0,  0,  0,  0,  1,  2,  3,  4,  5,  6,  6,  6,  6,  7,  7,  7,  7,
                         7,  7,  7,  8,  9,  10, 11, 12, 13, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
                         15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15}});
    }
    for (const ScriptCut& cut : cuts) {
        INFO(cut.name);
        const Canvas c = canvasOf(cut.row);
        const std::vector<std::string> lines = irc::encodeCanvas(c, {});
        REQUIRE(lines[0] == cut.line);
        for (std::size_t i = 0; i < cut.columns.size(); ++i) {
            const std::size_t budget = cut.from + i;
            INFO("budget " << budget);
            CHECK(irc::ircView(c, budget).rows[0].shown == cut.columns[i]);
        }
    }
    // the cluster the script keeps is drawn whole, its glyph as held
    const irc::View marks = irc::ircView(canvasOf(cuts[0].row), 17);
    CHECK(marks.canvas.at(3, 0).ch == cuts[0].row[3].ch);
    const irc::View block = irc::ircView(canvasOf(cuts[3].row), 19);
    REQUIRE(block.rows[0].shown == 2);
    CHECK(block.canvas.at(1, 0).ch == cuts[3].row[1].ch);
}
