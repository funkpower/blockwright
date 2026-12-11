// The bundled Library (PLAN §12 "What ships"): every stamp in the repo's
// library/ reads and checks clean, lints clean, fits one IRC line, is signed
// funkpower, sits in library/<category>/, has a shape of its own and can be
// found.

#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/library.h"
#include "blockwright/prefab.h"
#include "blockwright/selection.h"
#include "blockwright/stamp_slice.h"

#include "../cli/lint.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace bw;
using namespace bw::library;
namespace fs = std::filesystem;

namespace {

const fs::path kBundled = BW_BUNDLED_LIBRARY;

bool blankAt(const Canvas& c, int x, int y) { return isBlank(c.at(x, y)); }

// Whether a frame's middle is open: its centre cell is blank, and the blank
// cells joined to the centre (4-connected) stay off the outer ring and are at
// least half of the cells inside it. A filled box with a pinhole fails, and
// so does a frame whose "opening" leaks out through a gap in its ring.
bool hasOpening(const Canvas& c) {
    const int w = c.width(), h = c.height();
    if (w < 3 || h < 3 || !blankAt(c, w / 2, h / 2))
        return false;
    std::vector<char> seen(static_cast<size_t>(w) * h, 0);
    std::vector<std::pair<int, int>> todo{{w / 2, h / 2}};
    seen[static_cast<size_t>(h / 2) * w + w / 2] = 1;
    int open = 0;
    while (!todo.empty()) {
        const auto [x, y] = todo.back();
        todo.pop_back();
        if (x == 0 || y == 0 || x == w - 1 || y == h - 1)
            return false;
        ++open;
        for (const auto [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
            const int nx = x + dx, ny = y + dy;
            if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                continue;
            char& s = seen[static_cast<size_t>(ny) * w + nx];
            if (!s && blankAt(c, nx, ny)) {
                s = 1;
                todo.push_back({nx, ny});
            }
        }
    }
    return 2 * open >= (w - 2) * (h - 2);
}

// Whether every drawn cell shows black on black: a silhouette, which looks
// like nothing on the default canvas or in a thumbnail.
bool allBlack(const Stamp& s) {
    const Canvas& c = s.art.canvas;
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x) {
            if (isBlank(c.at(x, y)))
                continue;
            const Cell v = iceCell(c.at(x, y), s.art.ice);
            const bool lit = v.ch == U' ' || v.ch == U'\0' ? v.bg.paletteIndex() != 0
                                                             : v.fg.paletteIndex() != 0 || v.bg.paletteIndex() != 0;
            if (lit)
                return false;
        }
    return true;
}

Canvas grid(const std::vector<std::string>& rows) {
    Canvas c(static_cast<int>(rows[0].size()), static_cast<int>(rows.size()));
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x)
            if (rows[y][x] != '.') {
                c.at(x, y).ch = U'X';
                c.at(x, y).fg = Color::indexed(Grey);
            }
    return c;
}

} // namespace

TEST_CASE("the bundled library checks clean and holds the first set") {
    const ScanResult r = scan(kBundled);
    for (const Problem& p : r.problems)
        UNSCOPED_INFO(p.path.string() << ": " << p.message);
    CHECK(r.problems.empty());
    CHECK(r.stamps.size() >= 20);
    const std::set<std::string> expected{"buildings", "fire",    "frames", "land",  "plants", "smoke",
                                         "sky",       "symbols", "things", "trees", "water"};
    const std::vector<std::string> cats = categories(r.stamps);
    CHECK(std::set<std::string>(cats.begin(), cats.end()) == expected);
}

TEST_CASE("every bundled stamp's widest IRC row is under the budget") {
    for (const Stamp& s : scan(kBundled).stamps) {
        INFO(s.path.string());
        CHECK(s.meta.ircBytes == widestRowBytes(s.art.canvas));
        CHECK(s.meta.ircBytes < irc::kEfnetWeechatBudget);
        // and as WeeChat's ascii script sends it (#364)
        CHECK(widestSentRow(s.art.canvas, irc::kEfnetWeechatBudget).sent < irc::kEfnetWeechatBudget);
    }
}

// The lint (`blockwright-cli lint`) of every stamp, but for trailing black:
// a stamp's blank cells are its transparent area, so a part that isn't a
// rectangle has black at the ends of its shorter rows by design. The stamps
// library-maker/make_stamps.cpp writes lint clean; the ones cut from
// pieces before it carry the findings counted below, pinned exactly: a
// stamp that improves fails until its pin is lowered, so it can't slip back.
TEST_CASE("every bundled stamp lints clean but for its transparent area") {
    const std::map<std::string, size_t> handCut{
        {"buildings/log-cabin", 15},    {"fire/wall-of-fire", 105},  {"land/boulder", 25},
        {"land/far-range", 7},          {"land/grey-peaks", 82},     {"land/snowy-range", 6},
        {"sky/cloud-wisp", 48},         {"sky/lightning", 1},        {"smoke/chimney-smoke", 69},
        {"smoke/smoke-column", 11},     {"smoke/smoke-pall", 16},    {"trees/spruce-line-mid", 37},
        {"trees/spruce-line-near", 47}, {"trees/tall-spruce", 5},    {"water/surf", 71},
        {"water/whitewater", 6},
    };
    std::set<std::string> seen;
    for (const Stamp& s : scan(kBundled).stamps) {
        const std::string rel = s.meta.category + "/" + s.path.stem().string();
        INFO(rel);
        lint::LintReport r = bwcli::lintDocument(s.art, {});
        std::erase_if(r.findings, [](const lint::Finding& f) { return f.kind == lint::Finding::Kind::TrailingBlack; });
        INFO(bwcli::lintText(r));
        const auto pinned = handCut.find(rel);
        const size_t allowed = pinned == handCut.end() ? 0 : pinned->second;
        if (r.findings.size() < allowed)
            FAIL_CHECK(rel << " improved to " << r.findings.size() << " findings from its pin of " << allowed
                           << ": lower the pin in handCut to " << r.findings.size());
        CHECK(r.findings.size() <= allowed);
        if (pinned != handCut.end())
            seen.insert(rel);
    }
    CHECK(seen.size() == handCut.size());  // a pinned stamp that is gone comes off the list
}

TEST_CASE("every bundled stamp is signed and filed under its category") {
    for (const Stamp& s : scan(kBundled).stamps) {
        INFO(s.path.string());
        REQUIRE(s.art.sauce.has_value());
        CHECK(s.art.sauce->author == "funkpower");
        CHECK(s.name.size() <= Sauce::kTitleLen);
        CHECK(s.path.parent_path().filename().string() == s.meta.category);
        CHECK(s.path.stem().string() == slug(s.path.stem().string()));
    }
}

// The shape rule. A stamp is trimmed to its part: its first and last row and
// column each hold a drawn (non-blank) cell, so it lands where it is dropped
// with no empty margin. Then either
//  - it is a frame (category "frames"): its middle is open (hasOpening), so
//    what it is placed around shows through; or
//  - it is any other part: its outer ring holds at least one blank cell, so
//    it has an outline of its own and is not a filled rectangle that would
//    cover the scene it is dropped on with its own background.
TEST_CASE("every bundled stamp is trimmed and has a transparent border, or is a frame") {
    for (const Stamp& s : scan(kBundled).stamps) {
        INFO(s.path.string());
        const Canvas& c = s.art.canvas;
        const int w = c.width(), h = c.height();
        REQUIRE(w >= 1);
        REQUIRE(h >= 1);
        bool top = false, bottom = false, left = false, right = false, ringBlank = false;
        for (int x = 0; x < w; ++x) {
            top |= !blankAt(c, x, 0);
            bottom |= !blankAt(c, x, h - 1);
            ringBlank |= blankAt(c, x, 0) || blankAt(c, x, h - 1);
        }
        for (int y = 0; y < h; ++y) {
            left |= !blankAt(c, 0, y);
            right |= !blankAt(c, w - 1, y);
            ringBlank |= blankAt(c, 0, y) || blankAt(c, w - 1, y);
        }
        CHECK(top);
        CHECK(bottom);
        CHECK(left);
        CHECK(right);
        if (s.meta.category == "frames") {
            CHECK(hasOpening(c));
        } else {
            CHECK(ringBlank);
        }
    }
}

TEST_CASE("the frame rule wants a real opening, not a pinhole") {
    // A ring one cell thick: open.
    CHECK(hasOpening(grid({"XXXXX", "X...X", "X...X", "X...X", "XXXXX"})));
    // The hazard frame's shape: a thick ring with a wide middle.
    CHECK(hasOpening(grid({"XXXXXXXX", "XX....XX", "XX....XX", "XXXXXXXX"})));
    // A filled box with one blank cell off centre (the round-1 counterexample).
    CHECK_FALSE(hasOpening(grid({"XXXXX", "X.XXX", "XXXXX", "XXXXX", "XXXXX"})));
    // A filled box with a blank centre and nothing else.
    CHECK_FALSE(hasOpening(grid({"XXXXXXX", "XXXXXXX", "XXXXXXX", "XXX.XXX", "XXXXXXX", "XXXXXXX", "XXXXXXX"})));
    // A ring with a gap: the opening leaks to the edge.
    CHECK_FALSE(hasOpening(grid({"XXXXX", "X...X", "X....", "X...X", "XXXXX"})));
    // Too small to have a middle.
    CHECK_FALSE(hasOpening(grid({"XX", "XX"})));
}

// A stamp drawn only in black is a silhouette for a lit sky: on the default
// black canvas and in its thumbnail it shows nothing, so the dock's search is
// how it is found.
TEST_CASE("every all-black bundled stamp is tagged silhouette and dark") {
    int silhouettes = 0;
    for (const Stamp& s : scan(kBundled).stamps) {
        INFO(s.path.string());
        if (!allBlack(s))
            continue;
        ++silhouettes;
        CHECK(matches(s, "silhouette dark"));
    }
    CHECK(silhouettes >= 1);  // the palm
    const ScanResult r = scan(kBundled);
    const auto palm = std::find_if(r.stamps.begin(), r.stamps.end(),
                                   [](const Stamp& s) { return s.path.stem() == "palm-silhouette"; });
    REQUIRE(palm != r.stamps.end());
    CHECK(allBlack(*palm));
    CHECK(matches(*palm, "dark"));
}

TEST_CASE("every bundled stamp is CP437: no byte order mark, no encoding key, and CP437 holds its cells") {
    // #336: only the user library holds UTF-8 stamps. Saved again from its
    // cells, a bundled stamp is the same two files but for the SAUCE author
    // and date bw-make-stamps sets, so CP437 holds every cell as it is (a
    // cell it couldn't would make encodeStamp write UTF-8) and Save to
    // Library still writes what it wrote before #336, byte for byte.
    const ScanResult r = scan(kBundled);
    REQUIRE_FALSE(r.stamps.empty());
    for (const Stamp& s : r.stamps) {
        INFO(s.path.string());
        const std::string ans = readRegularFile(s.path);
        const std::string json = readRegularFile(pairedSidecar(s.path));
        CHECK_FALSE(ans.starts_with("\xEF\xBB\xBF"));
        CHECK(json.find("\"encoding\"") == std::string::npos);
        CHECK(s.meta.encoding == TextEncoding::Cp437);
        CHECK(s.art.encoding == TextEncoding::Cp437);
        StampFiles again = encodeStamp(s.name, s.meta.category, s.meta.tags, s.block(), s.art.ice, s.meta.slice);
        REQUIRE(again.ans.size() == ans.size());
        const size_t sauce = ans.size() - 128;
        again.ans.replace(sauce + 42, 20, ans, sauce + 42, 20);  // the author
        again.ans.replace(sauce + 82, 8, ans, sauce + 82, 8);    // the date
        CHECK(again.ans == ans);
        CHECK(again.json == json);
    }
}

// The bundled frames (PLAN §12, #345 slice 2) are resizable: each re-cuts to
// its minimum, to odd sizes and to a full screen, and every size lints as
// clean as the stamp itself and fits one IRC line per row.
TEST_CASE("every bundled frame is resizable and re-cuts clean at its minimum, odd sizes and a full screen") {
    std::set<std::string> frames;
    for (const Stamp& s : scan(kBundled).stamps) {
        if (s.meta.category != "frames")
            continue;
        const std::string rel = s.path.stem().string();
        INFO(rel);
        REQUIRE(s.meta.slice);
        const StampSlice& sl = *s.meta.slice;
        CHECK(sl.width);
        CHECK(sl.height);
        CHECK(sliceProblem(s.block(), sl).empty());
        frames.insert(rel);
        const int minW = sliceMinimumWidth(s.block(), sl), minH = sliceMinimumHeight(s.block(), sl);
        for (const auto& [w, h] : std::vector<std::pair<int, int>>{
                 {minW, minH}, {minW + 1, minH + 1}, {minW + 7, minH + 4}, {s.art.canvas.width() + 3, s.art.canvas.height() + 1},
                 {s.art.canvas.width() - 1, s.art.canvas.height() - 1}, {80, 24}}) {
            INFO(w << "x" << h);
            const std::optional<CellBlock> b = resizeStamp(s.block(), sl, w, h);
            REQUIRE(b);
            AnsiDocument art = s.art;
            art.canvas = Canvas(w, h);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    art.canvas.at(x, y) = b->at(x, y);
            // the corners stay whole
            CHECK(b->at(0, 0) == s.block().at(0, 0));
            CHECK(b->at(w - 1, h - 1) == s.block().at(s.art.canvas.width() - 1, s.art.canvas.height() - 1));
            lint::LintReport r = bwcli::lintDocument(art, {});
            std::erase_if(r.findings, [](const lint::Finding& f) { return f.kind == lint::Finding::Kind::TrailingBlack; });
            INFO(bwcli::lintText(r));
            CHECK(r.findings.empty());
            CHECK(widestRowBytes(art.canvas) < irc::kEfnetWeechatBudget);
            CHECK(widestSentRow(art.canvas, irc::kEfnetWeechatBudget).sent < irc::kEfnetWeechatBudget);
            // what repeats in the middle is the opening, blank at any size
            for (int y = sl.top; y < h - sl.bottom; ++y)
                for (int x = sl.left; x < w - sl.right; ++x)
                    CHECK(blankAt(art.canvas, x, y));
        }
    }
    CHECK(frames == std::set<std::string>{"bevel-frame", "double-line-frame", "hazard-frame", "line-frame"});
}

// Smart prefabs (#558): every bundled entry scans clean, and its preset
// drawn at 80x25 lints clean but for the key colour it leaves blank.
TEST_CASE("every bundled smart prefab scans clean and its preset renders lint clean at 80x25") {
    const ScanResult r = scan(kBundled);
    for (const Problem& p : r.problems)
        UNSCOPED_INFO(p.path.string() << ": " << p.message);
    CHECK(r.problems.empty());
    std::set<std::string> names;
    std::set<std::string> kinds;
    for (const PrefabEntry& e : r.prefabs) {
        INFO(e.path.string());
        names.insert(e.name);
        kinds.insert(e.prefab);
        CHECK_FALSE(e.category.empty());
        const std::string input = "{\"canvas\": {\"width\": 80, \"height\": 25, \"ice\": true}, \"params\": " + e.params + "}";
        const AnsiDocument doc = parseAnsi(prefab::renderAns(e.prefab, input));
        lint::LintReport report = bwcli::lintDocument(doc, {});
        // the key colour's blank cells are the layer's transparent area
        std::erase_if(report.findings, [](const lint::Finding& f) {
            return f.kind == lint::Finding::Kind::TrailingBlack || f.kind == lint::Finding::Kind::BlankEdgeRows;
        });
        INFO(bwcli::lintText(report));
        CHECK(report.findings.empty());
    }
    for (const char* want : {"Dawn sky", "Day sky", "Dusk sky", "Night sky", "Sparse star field", "Dense star field"})
        CHECK(names.count(want) == 1);
    CHECK(kinds == std::set<std::string>{"sky", "stars"});
}
