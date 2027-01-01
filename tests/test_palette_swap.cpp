// Palette swaps and colour remaps (#497, PLAN §8, Palettes): the presets,
// XBIN's 6-bit rounding, the map parser, remap and fit, palette files, and
// the project manifest's palette.

#include "util.h"

#include "blockwright/irc.h"
#include "blockwright/lint_rules.h"
#include "blockwright/micron.h"
#include "blockwright/mirc.h"
#include "blockwright/palette_swap.h"
#include "blockwright/project.h"
#include "blockwright/xbin.h"

#include <catch2/catch_test_macros.hpp>

#include <QJsonArray>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <QJsonDocument>
#include <QJsonObject>

using namespace bw;

namespace {

Palette reversed(const Palette& p) {
    Palette r{};
    for (std::size_t i = 0; i < 16; ++i)
        r[i] = p[15 - i];
    return r;
}

Cell cell(std::uint8_t fg, std::uint8_t bg, char32_t ch = U'A') {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    return c;
}

std::string xbinFixture() { return bwtest::readFile(bwtest::dataDir() / "xbin" / "tux-palette-font.xb"); }

} // namespace

TEST_CASE("writeXbin counts a palette it rounds, and writes a 6-bit one back exactly", "[palette][xbin]") {
    AnsiDocument d = parseXbin(xbinFixture());
    REQUIRE(customPalette(d));
    AnsiOutput out = writeXbin(d);
    CHECK(out.paletteRounded == 0);
    CHECK_FALSE(out.lossy());
    CHECK(parseXbin(out.bytes).palette == d.palette);

    d.palette = palettePreset("xterm")->colours;  // 0xcd, 0xee and 0x7f aren't 6-bit
    out = writeXbin(d);
    CHECK(out.paletteRounded == xbinRoundedEntries(*d.palette));
    CHECK(out.paletteRounded > 0);
    CHECK(out.lossy());
    // what it reads back as is each channel's top 6 bits
    const Palette back = *parseXbin(out.bytes).palette;
    for (std::size_t i = 0; i < 16; ++i) {
        INFO(i);
        CHECK(back[i].r == std::uint8_t(((*d.palette)[i].r >> 2) << 2 | ((*d.palette)[i].r >> 2) >> 4));
    }
}

TEST_CASE("remapEdit maps indexed colours, leaves RGB and transparent cells, and keeps to its area",
          "[palette][remap]") {
    Canvas cv(4, 2);
    cv.at(0, 0) = cell(3, 1);
    cv.at(1, 0) = cell(11, 3, U'█');
    Cell rgb = cell(3, 0);
    rgb.fg = Color::fromRgb({1, 2, 3});
    cv.at(2, 0) = rgb;
    Cell hole = cell(3, 3);
    hole.transparent = true;
    cv.at(3, 0) = hole;
    cv.at(0, 1) = cell(3, 3);
    const ColourMap swap = swapColourMap(3, 11);

    const CellEdit all = remapEdit(cv, swap);
    Canvas after = cv;
    all.apply(after);
    CHECK(after.at(0, 0).fg == Color::indexed(11));
    CHECK(after.at(0, 0).bg == Color::indexed(1));
    CHECK(after.at(0, 0).ch == cv.at(0, 0).ch);
    CHECK(after.at(1, 0).fg == Color::indexed(3));
    CHECK(after.at(1, 0).bg == Color::indexed(11));
    CHECK(after.at(2, 0).fg == Color::fromRgb({1, 2, 3}));  // RGB stays
    CHECK(after.at(2, 0).bg == Color::indexed(0));
    CHECK(identical(after.at(3, 0), hole));  // transparent stays
    CHECK(after.at(0, 1).fg == Color::indexed(11));
    // nor are the blank cells (grey on black), nor the RGB cell's black
    CHECK(all.changes.size() == 3);
    all.revert(after);
    CHECK(after == cv);

    // a pixel layer's half pixel is in a transparent cell's foreground
    const CellEdit pixels = remapEdit(cv, swap, std::nullopt, true);
    CHECK(pixels.changes.size() == 4);

    const CellEdit area = remapEdit(cv, swap, CellRect{0, 1, 4, 1});
    REQUIRE(area.changes.size() == 1);
    CHECK(area.changes[0].x == 0);
    CHECK(area.changes[0].y == 1);
    // an area past the canvas is cut to it
    CHECK(remapEdit(cv, swap, CellRect{-5, -5, 100, 100}).changes.size() == 3);

    CHECK(remapEdit(cv, identityColourMap()).empty());
    Canvas c2 = cv, expect = cv;
    all.apply(expect);
    CHECK(remapCanvas(c2, swap) == 3);
    CHECK(c2 == expect);
}

TEST_CASE("readPaletteFile reads GIMP, JASC, hex and XBIN palettes", "[palette][file]") {
    std::string gpl = "GIMP Palette\nName: test\nColumns: 8\n# a comment\n";
    std::string jasc = "JASC-PAL\r\n0100\r\n16\r\n";
    std::string hex;
    for (const Rgb& c : reversed(kPalette)) {
        gpl += std::to_string(c.r) + " " + std::to_string(c.g) + "\t" + std::to_string(c.b) + "  name\n";
        jasc += std::to_string(c.r) + " " + std::to_string(c.g) + " " + std::to_string(c.b) + "\r\n";
        char buf[8];
        std::snprintf(buf, sizeof buf, "%02x%02X%02x", c.r, c.g, c.b);
        hex += (hex.size() % 2 ? "#" : "") + std::string(buf) + "\n\n";
    }
    std::string error;
    int n = 0;
    auto p = readPaletteFile("p.gpl", gpl, &error, &n);
    REQUIRE(p);
    CHECK(*p == reversed(kPalette));
    CHECK(n == 16);
    p = readPaletteFile("p.pal", jasc, &error);
    REQUIRE(p);
    CHECK(*p == reversed(kPalette));
    p = readPaletteFile("p.hex", hex, &error);
    REQUIRE(p);
    CHECK(*p == reversed(kPalette));

    // more than 16: the first 16, and how many it had
    p = readPaletteFile("p.hex", hex + "123456\n", &error, &n);
    REQUIRE(p);
    CHECK(n == 17);
    CHECK(*p == reversed(kPalette));

    // an XBIN's own, and the standard one for an XBIN without one
    const std::string xb = xbinFixture();
    p = readPaletteFile("t.xb", xb);
    REQUIRE(p);
    CHECK(*p == *parseXbin(xb).palette);
    AnsiDocument plain = parseXbin(xb);
    plain.palette.reset();
    p = readPaletteFile("plain.xb", writeXbin(plain).bytes);
    REQUIRE(p);
    CHECK(*p == kPalette);

    for (const std::string& bad : {std::string("ff0000\n00ff00\n"), std::string("GIMP Palette\n1 2\n"),
                                   std::string("hello\n"), std::string(), std::string("JASC-PAL\n0100\n")}) {
        INFO(bad);
        error.clear();
        CHECK_FALSE(readPaletteFile("x.txt", bad, &error));
        CHECK_FALSE(error.empty());
    }
    readPaletteFile("x.hex", "ff0000\n00ff00\n", &error);
    CHECK(error == "the palette has 2 colours; it needs 16");
}

TEST_CASE("a project keeps a palette: the manifest's list, and cga for the standard one", "[palette][project]") {
    AnsiDocument d = parseXbin(xbinFixture());
    project::Project p = project::fromAnsi(d);
    REQUIRE(p.palette);
    CHECK(*p.palette == *d.palette);
    project::Entries e = project::encode(p);
    const QJsonObject m = QJsonDocument::fromJson(QByteArray::fromStdString(e.at("manifest.json"))).object();
    REQUIRE(m.value("palette").isArray());
    CHECK(m.value("palette").toArray().size() == 16);
    CHECK(m.value("palette").toArray()[0].toString().size() == 7);
    const project::Project back = project::decode(e);
    CHECK(back.palette == p.palette);
    // flattened, it is the document's palette again, which an XBIN writes
    const AnsiDocument flat = project::toAnsi(back);
    CHECK(flat.palette == d.palette);
    CHECK(parseXbin(writeXbin(flat).bytes).palette == d.palette);

    // the standard palette is "cga", as before
    p.palette.reset();
    e = project::encode(p);
    CHECK(QJsonDocument::fromJson(QByteArray::fromStdString(e.at("manifest.json"))).object().value("palette") ==
          QJsonValue(QStringLiteral("cga")));
    CHECK_FALSE(project::decode(e).palette);
    p.palette = kPalette;
    CHECK(QJsonDocument::fromJson(QByteArray::fromStdString(project::encode(p).at("manifest.json")))
              .object()
              .value("palette") == QJsonValue(QStringLiteral("cga")));
}

TEST_CASE("a project's palette that isn't cga or 16 #rrggbb colours is refused", "[palette][project]") {
    project::Project p = project::fromAnsi(parseXbin(xbinFixture()));
    const project::Entries good = project::encode(p);
    const auto with = [&](const QJsonValue& palette) {
        project::Entries e = good;
        QJsonObject m = QJsonDocument::fromJson(QByteArray::fromStdString(e.at("manifest.json"))).object();
        m.insert("palette", palette);
        e["manifest.json"] = QJsonDocument(m).toJson().toStdString();
        return e;
    };
    QJsonArray list = QJsonDocument::fromJson(QByteArray::fromStdString(good.at("manifest.json")))
                          .object()
                          .value("palette")
                          .toArray();
    CHECK(project::decode(with(list)).palette == p.palette);
    QJsonArray upper = list;
    upper[0] = QStringLiteral("#AABBCC");
    CHECK((*project::decode(with(upper)).palette)[0] == Rgb{0xaa, 0xbb, 0xcc});
    QJsonArray shorter = list;
    shorter.removeLast();
    QJsonArray bad = list;
    bad[3] = QStringLiteral("#12345g");
    QJsonArray sign = list;
    sign[3] = QStringLiteral("#+12345");
    QJsonArray number = list;
    number[3] = 7;
    for (const QJsonValue& v : {QJsonValue(QStringLiteral("vga")), QJsonValue(shorter), QJsonValue(bad),
                                QJsonValue(sign), QJsonValue(number), QJsonValue(3)}) {
        INFO(QJsonDocument(QJsonArray{v}).toJson().toStdString());
        CHECK_THROWS_AS(project::decode(with(v)), project::ProjectError);
    }
}
