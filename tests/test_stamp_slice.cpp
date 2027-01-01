// Resizable Library stamps (#345 slice 2, PLAN §12): the slice insets a
// stamp's sidecar may carry, how they are checked, and the re-cut that
// resizes a frame or band through drawFrame.

#include "util.h"

#include "blockwright/canvas.h"
#include "blockwright/cp437.h"
#include "blockwright/frame.h"
#include "blockwright/library.h"
#include "blockwright/selection.h"
#include "blockwright/stamp_slice.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <climits>
#include <fstream>
#include <string>

using namespace bw;
using namespace bw::library;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::path(BW_TEST_TMP) / "stamp-slice" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

Cell cell(char32_t ch, int fg = Grey) {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(std::uint8_t(fg));
    c.bg = Color::indexed(Black);
    return c;
}

// A block from rows of glyphs, all light grey on black.
CellBlock rows(std::initializer_list<std::u32string> rs) {
    const int h = int(rs.size()), w = int(rs.begin()->size());
    CellBlock b(w, h);
    int y = 0;
    for (const std::u32string& r : rs) {
        for (int x = 0; x < w; ++x)
            b.at(x, y) = cell(r[size_t(x)]);
        ++y;
    }
    return b;
}

// A 3x3 box: one cell of each corner, edge and middle.
CellBlock box() { return rows({U"┌─┐", U"│ │", U"└─┘"}); }

// A band whose middle is three different cells, so the tiling shows.
CellBlock band() { return rows({U"[abc]"}); }

constexpr StampSlice kFrame{1, 1, 1, 1, true, true};

} // namespace

TEST_CASE("a frame's or band's sidecar carries its insets after ircBytes") {
    const StampFiles frame = encodeStamp("Box", "frames", {"frame"}, box(), false, kFrame);
    CHECK_THAT(frame.json, ContainsSubstring("\"ircBytes\": " ));
    CHECK_THAT(frame.json, ContainsSubstring(",\n  \"insets\": [1, 1, 1, 1]\n}"));
    const StampFiles b = encodeStamp("Band", "frames", {}, band(), false, StampSlice{2, 1, 0, 0, true, false});
    CHECK_THAT(b.json, ContainsSubstring("\"insets\": [2, 1]\n"));
    // a stamp of a fixed size is written as before
    CHECK(encodeStamp("Box", "frames", {}, box(), false).json.find("insets") == std::string::npos);

    const fs::path dir = scratch("roundtrip");
    writeStamp(dir / "box.ans", frame);
    writeStamp(dir / "band.ans", b);
    CHECK(readStamp(dir / "box.ans").meta.slice == kFrame);
    CHECK(readStamp(dir / "band.ans").meta.slice == StampSlice{2, 1, 0, 0, true, false});
    const ScanResult r = scan(dir);
    CHECK(r.problems.empty());
    CHECK(r.stamps.size() == 2);
}
