// User frame styles (#345 slice 3): a selection cut into a frame style
// (frameStyleFromCells), its .frame.json in a library, and the scan that
// finds it.

#include "blockwright/frame.h"
#include "blockwright/library.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QtGlobal>

#include <climits>
#include <filesystem>
#include <fstream>
#include <sstream>

using namespace bw;
namespace fs = std::filesystem;

namespace {

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::path(BW_TEST_TMP) / "frame-library" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

Cell cell(char32_t ch, int fg, int bg = Black) {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(std::uint8_t(fg));
    c.bg = Color::indexed(std::uint8_t(bg));
    return c;
}

// A 4x3 box drawn as a selection would hold it: + corners, - and | edges
// in two colours, a dash gap (a blank, so transparent), and an x in the
// middle that only a filled style draws.
Canvas box() {
    Canvas c(4, 3);
    const std::u32string rows[] = {U"+- +", U"|xx|", U"+--+"};
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 4; ++x)
            if (rows[y][x] != U' ')
                c.at(x, y) = cell(rows[y][x], x == 0 ? LightRed : White, Blue);
    return c;
}

} // namespace

TEST_CASE("a frame style is written to the library as <slug>.frame.json, never over another file") {
    const fs::path dir = scratch("write") / "made";  // made by the write
    const auto s = frameStyleFromCells(box(), "", "Rope Edge", 1, 1, 1, 1, false, true);
    REQUIRE(s);
    const fs::path p = library::writeFrameStyle(dir, *s);
    CHECK(p == dir / "rope-edge.frame.json");
    CHECK(library::isFrameStyleName(p));
    CHECK(library::isFrameStyleName("A.FRAME.JSON"));
    CHECK_FALSE(library::isFrameStyleName(".frame.json"));
    CHECK_FALSE(library::isFrameStyleName("a.json"));
    const library::FrameStyleEntry e = library::readFrameStyleEntry(p);
    CHECK(e.path == p);
    CHECK(e.style.id == "rope-edge");
    CHECK(e.style.name == "Rope Edge");
    CHECK(e.style.source == s->source);
    CHECK(e.style.keepBg == s->keepBg);

    // the same name again takes the next free slot
    const std::string first = slurp(p);
    const fs::path q = library::writeFrameStyle(dir, *s);
    CHECK(q == dir / "rope-edge-2.frame.json");
    CHECK(library::readFrameStyleEntry(q).style.id == "rope-edge-2");
    CHECK(slurp(p) == first);
    CHECK(library::frameStylePathFor(dir, "Rope Edge") == dir / "rope-edge-3.frame.json");

    // a style with no name, or one holding a control character, isn't written
    FrameStyle unnamed = *s;
    unnamed.name = "  ";
    CHECK_THROWS_AS(library::writeFrameStyle(dir, unnamed), library::LibraryError);
    unnamed.name = "a\tb";
    CHECK_THROWS_AS(library::writeFrameStyle(dir, unnamed), library::LibraryError);
    // nor one the JSON form refuses
    FrameStyle bad = *s;
    bad.left = 4;
    CHECK_THROWS_AS(library::writeFrameStyle(dir, bad), library::LibraryError);
}
