// Glow brush (PLAN §10, "Shading"): a light's colour spilling into the
// dark beside its source, one rung a cell down to the ground.

#include "portable_random.h"
#include "blockwright/ansi.h"
#include "blockwright/brush.h"
#include "blockwright/brushes/glow.h"
#include "blockwright/brushes/shading.h"
#include "blockwright/lint.h"
#include "blockwright/palette.h"
#include "blockwright/ramp.h"
#include "blockwright/selection.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace bw;

namespace {

using Point = std::pair<int, int>;

Ramp steel() { return *findRamp("steel"); }  // k K w W, rungs 0..12
Ramp sea() { return *findRamp("sea"); }

// A black canvas with the given cells at the given rungs of `ramp`.
Canvas lamps(int w, int h, const std::vector<std::pair<Point, int>>& at, const Ramp& ramp = steel()) {
    Canvas c(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            c.at(x, y) = rungCell(ramp, 0);
    for (const auto& [p, r] : at)
        c.at(p.first, p.second) = rungCell(ramp, r);
    return c;
}

// One stroke: a square dab over the whole canvas.
Canvas glowed(const Canvas& c, const Brush& b, const StrokeOptions& o = {}) {
    BrushSettings s;
    s.size = kMaxBrushSize;
    s.tip = Tip::Square;
    Stroke st(c, b, s, o);
    st.addDab({c.width() / 2, c.height() / 2});
    return st.preview();
}

// Each cell's rung on `ramp` in hex, '.' for the ground, '?' off the ramp.
std::string rungs(const Canvas& c, const Ramp& ramp = steel()) {
    std::string out;
    for (int y = 0; y < c.height(); ++y) {
        for (int x = 0; x < c.width(); ++x) {
            const auto r = rungOf(ramp, c.at(x, y));
            out += !r ? '?' : *r == 0 ? '.' : "0123456789abcdefghijklmnop"[*r];
        }
        out += '\n';
    }
    return out;
}

std::set<Point> changedCells(const Canvas& before, const Canvas& after) {
    std::set<Point> out;
    for (int y = 0; y < after.height(); ++y)
        for (int x = 0; x < after.width(); ++x)
            if (!(before.at(x, y) == after.at(x, y)))
                out.insert({x, y});
    return out;
}

std::vector<std::string> lintAdded(const Canvas& before, const Canvas& after, const Ramp& ramp) {
    std::vector<std::pair<int, int>> changed;
    for (const auto& p : changedCells(before, after))
        changed.push_back(p);
    std::vector<std::string> out;
    for (const auto& f : lint::addedFindingsOnce(before, after, ramp, changed))
        out.push_back(f.message);
    return out;
}

// Random lamps on a dark scene for `ramp`: one to four small blocks of the
// ramp's top two rungs, a few cells already lit part way, some cells of
// another ramp's hue and a line of text; in some canvases one cell in eight
// blinks. With `mx` and `my` the canvas is mirrored left to right and top
// to bottom.
Canvas scene(std::mt19937& rng, const Ramp& ramp, int W, int H, bool mx = false, bool my = false) {
    const auto pick = [&](int lo, int hi) { return bwtest::uniformInt(rng, lo, hi); };
    const int top = ramp.topRung();
    Canvas c = lamps(W, H, {}, ramp);
    const Ramp& other = namedRamps()[size_t(pick(0, int(namedRamps().size()) - 1))];
    for (int i = 0, n = pick(1, 4); i < n; ++i) {
        const int x0 = pick(0, W - 1), y0 = pick(0, H - 1), w = pick(1, 4), h = pick(1, 2), r = top - pick(0, 1);
        for (int y = y0; y < std::min(H, y0 + h); ++y)
            for (int x = x0; x < std::min(W, x0 + w); ++x)
                c.at(x, y) = rungCell(ramp, r);
    }
    for (int i = 0, n = pick(0, 6); i < n; ++i)
        c.at(pick(0, W - 1), pick(0, H - 1)) = rungCell(ramp, pick(1, top));
    for (int i = 0, n = pick(0, 4); i < n; ++i)
        c.at(pick(0, W - 1), pick(0, H - 1)) = rungCell(other, pick(1, other.topRung()));
    if (pick(0, 3) == 0) {
        const int y = pick(0, H - 1);
        for (int x = pick(0, W - 1), e = std::min(W, x + 4); x < e; ++x)
            c.at(x, y) = Cell{U'a', Color::indexed(Grey), Color::indexed(Black)};
    }
    if (pick(0, 3) == 0)
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                if (pick(0, 7) == 0)
                    c.at(x, y).attrs |= attr::Blink;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            if (mx && x >= (W + 1) / 2)
                c.at(x, y) = c.at(W - 1 - x, y);
        }
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (my && y >= (H + 1) / 2)
                c.at(x, y) = c.at(x, H - 1 - y);
    return c;
}

// Every changed cell of `out` with its mirror orbit under `sym` changed
// whole, each image to the same cell.
bool orbitsWhole(const Canvas& start, const Canvas& out, const Symmetry& sym) {
    for (const auto& [x, y] : changedCells(start, out))
        for (const Dab& o : symmetryDabs(sym, Dab{x, y}, out.width(), out.height()))
            if (out.at(o.x, o.y) == start.at(o.x, o.y) || !(out.at(o.x, o.y) == out.at(x, y)))
                return false;
    return true;
}

} // namespace

TEST_CASE("a lamp lights the cells beside it one rung a cell, a row counting as two columns", "[glow]") {
    const Canvas c = lamps(11, 5, {{{5, 2}, 12}});
    CHECK(rungs(glowed(c, GlowBrush(steel(), 2, 2, false))) ==
          "...........\n"
          ".....b.....\n"
          "...abcba...\n"
          ".....b.....\n"
          "...........\n");
    // reach 4: two rows up and down, four columns across, one rung a cell
    CHECK(rungs(glowed(lamps(13, 7, {{{6, 3}, 12}}), GlowBrush(steel(), 4, 2, false))) ==
          ".............\n"
          "......a......\n"
          "...9abbba9...\n"
          "..89abcba98..\n"
          "...9abbba9...\n"
          "......a......\n"
          ".............\n");
    CHECK(glowRung(c, steel(), 4, 2) == 11);
    CHECK(glowRung(c, steel(), 3, 2) == 10);
    CHECK(glowRung(c, steel(), 2, 2) == std::nullopt);
    CHECK(glowRung(c, steel(), 5, 2) == std::nullopt);  // the source itself
}

TEST_CASE("the glow falls from the source out with no ring and no skipped rung", "[glow]") {
    // a three-cell lamp at the top rung and one a rung below, at the
    // longest reach: every lit cell is one rung below its brightest lit
    // neighbour nearer the source, or a source's neighbour
    const Canvas c = lamps(30, 11, {{{8, 5}, 12}, {{9, 5}, 12}, {{10, 5}, 12}, {{20, 5}, 11}});
    const Canvas out = glowed(c, GlowBrush(steel(), kMaxGlowReach, 2, false));
    INFO(rungs(out));
    const auto at = [&](int x, int y) { return *rungOf(steel(), out.at(x, y)); };
    int lit = 0;
    for (int y = 0; y < 11; ++y)
        for (int x = 0; x < 30; ++x) {
            if (!at(x, y))
                continue;
            ++lit;
            for (const auto& [dx, dy] : std::vector<Point>{{1, 0}, {0, 1}})
                if (x + dx < 30 && y + dy < 11 && at(x + dx, y + dy))
                    CHECK(std::abs(at(x, y) - at(x + dx, y + dy)) <= 1);
        }
    CHECK(lit > 60);
    // the lamps are as they were; the second lamp's ladder starts at 10
    for (const Point p : {Point{8, 5}, Point{9, 5}, Point{10, 5}, Point{20, 5}})
        CHECK(out.at(p.first, p.second) == c.at(p.first, p.second));
    CHECK(at(21, 5) == 10);
    CHECK(at(2, 5) == 6);  // six cells from the lamp's end
    CHECK(at(16, 5) == 7);  // the lower lamp's ladder, four cells out, over the first's 6
    CHECK(at(15, 3) == 0);  // out of both reaches
    // no added ladder finding
    CHECK(lintAdded(c, out, steel()).empty());
}

TEST_CASE("the glow never darkens, and leaves the source, text and blinking cells alone", "[glow]") {
    Canvas c = lamps(9, 3, {{{4, 1}, 12}, {{3, 1}, 12 - 1}, {{5, 1}, 9}, {{6, 1}, 12 - 1}});
    c.at(2, 1) = Cell{U'x', Color::indexed(Grey), Color::indexed(Black)};
    c.at(4, 0) = rungCell(steel(), 2);
    c.at(4, 0).attrs |= attr::Blink;
    StrokeOptions o;
    o.ice = false;
    const Canvas out = glowed(c, GlowBrush(steel(), 2, 2, false), o);
    CHECK(out.at(3, 1) == c.at(3, 1));  // a source: unchanged
    CHECK(out.at(6, 1) == c.at(6, 1));  // lighter than its glow: unchanged
    CHECK(rungOf(steel(), out.at(5, 1)) == 11);  // darker: up to its glow
    CHECK(out.at(2, 1) == c.at(2, 1));  // text
    CHECK(out.at(4, 0) == c.at(4, 0));  // blinking with iCE off: off the ramp
    CHECK(rungOf(steel(), out.at(4, 2)) == 11);
    // with three source rungs the cell a rung below the top is a source too
    CHECK(glowed(c, GlowBrush(steel(), 2, 3, false)).at(5, 1) == out.at(5, 1));
}

TEST_CASE("where two glows meet the stronger wins and within a rung the first stays", "[glow]") {
    const Ramp blue = sea();  // k b c C, rungs 0..12
    Canvas c = lamps(9, 1, {{{0, 0}, 12}});
    c.at(8, 0) = rungCell(blue, 12);
    // the blue lamp's glow first, then the grey one's over it
    const Canvas once = glowed(c, GlowBrush(blue, 6, 2, false));
    CHECK(rungOf(blue, once.at(7, 0)) == 11);
    CHECK(rungOf(blue, once.at(2, 0)) == 6);
    const Canvas twice = glowed(once, GlowBrush(steel(), 6, 2, false));
    // grey 11 over blue 5 at x=1, 10 over 6 at 2 and 9 over 7 at 3: the
    // grey wins; grey 8 over blue 8 at 4 is within a rung: the blue stays
    CHECK(rungOf(steel(), twice.at(1, 0)) == 11);
    CHECK(rungOf(steel(), twice.at(2, 0)) == 10);
    CHECK(rungOf(steel(), twice.at(3, 0)) == 9);
    CHECK(twice.at(4, 0) == once.at(4, 0));
    CHECK(twice.at(5, 0) == once.at(5, 0));
    CHECK(twice.at(7, 0) == once.at(7, 0));
}

// How bright a cell shows, in quarters of luma: its shade's two colours
// mixed by the quarters the glyph covers (a space all background, a full
// block all foreground).
int shownLuma(const Cell& cell, bool ice) {
    const Cell c = iceCell(cell, ice);
    const auto luma = [](std::uint8_t i) {
        const Rgb& rgb = kPalette[i & 15];
        return 299 * rgb.r + 587 * rgb.g + 114 * rgb.b;
    };
    int q = 0;
    switch (c.ch.codePointOr(kNoCodePoint)) {
    case U' ': q = 0; break;
    case kShadeLight: q = 1; break;
    case kShadeMedium: q = 2; break;
    case kShadeDark: q = 3; break;
    default: q = 4; break;
    }
    return q * luma(c.fg.paletteIndex()) + (4 - q) * luma(c.bg.paletteIndex());
}

TEST_CASE("a cell on another ramp is never darkened, whatever the ramps' lengths or iCE", "[glow]") {
    // a Yellow skin lamp (skin's top, rung 16) beside light cyan, the top of
    // sea (12): skin's rung 15 would need a bright background, so with iCE
    // off the glow could only write rung 12, light red, which is darker
    const Ramp skin = *findRamp("skin");
    Canvas c = lamps(5, 1, {{{0, 0}, 16}}, skin);
    c.at(1, 0) = rungCell(sea(), 12);
    for (const bool ice : {false, true}) {
        INFO("ice " << ice);
        StrokeOptions o;
        o.ice = ice;
        const Canvas out = glowed(c, GlowBrush(skin, 2, 2, false), o);
        CHECK(out.at(1, 0) == c.at(1, 0));
    }
    // a Yellow sunset lamp (rung 20 of a longer ramp) beside White, the
    // brightest colour there is
    const Ramp sunset = *findRamp("sunset");
    Canvas d = lamps(5, 1, {{{0, 0}, 20}}, sunset);
    d.at(1, 0) = rungCell(steel(), 12);
    d.at(2, 0) = rungCell(steel(), 12);
    for (const bool ice : {true, false}) {
        INFO("ice " << ice);
        StrokeOptions o;
        o.ice = ice;
        const Canvas out = glowed(d, GlowBrush(sunset, 2, 2, false), o);
        CHECK(out.at(1, 0) == d.at(1, 0));
        CHECK(out.at(2, 0) == d.at(2, 0));
    }
    // every named ramp's lamp beside every rung of every other ramp that
    // isn't on the lamp's own (those climb its ladder), at every reach, iCE
    // on and off: a lit cell always shows brighter than it was
    int lit = 0;
    for (const Ramp& lamp : namedRamps())
        for (const Ramp& other : namedRamps()) {
            if (other.colours == lamp.colours)
                continue;
            for (int rung = 1; rung <= other.topRung(); ++rung)
                for (const bool ice : {false, true}) {
                    if (rungOf(lamp, iceCell(rungCell(other, rung), ice)))
                        continue;
                    for (int reach = kMinGlowReach; reach <= kMaxGlowReach; ++reach) {
                        Canvas e = lamps(8, 1, {{{0, 0}, lamp.topRung()}}, lamp);
                        for (int x = 1; x < 8; ++x)
                            e.at(x, 0) = rungCell(other, rung);
                        StrokeOptions o;
                        o.ice = ice;
                        const Canvas out = glowed(e, GlowBrush(lamp, reach, 2, false), o);
                        for (int x = 1; x < 8; ++x) {
                            if (out.at(x, 0) == e.at(x, 0))
                                continue;
                            ++lit;
                            INFO(lamp.name << " lamp over " << other.name << " rung " << rung << " at x " << x
                                           << ", ice " << ice << ", reach " << reach);
                            CHECK(shownLuma(out.at(x, 0), ice) > shownLuma(e.at(x, 0), ice));
                        }
                    }
                }
        }
    CHECK(lit > 0);
}

TEST_CASE("a cell of another ramp the glow lights keeps its underline, bold and italic", "[glow]") {
    Canvas c = lamps(5, 1, {{{0, 0}, 12}});
    c.at(1, 0) = rungCell(sea(), 2);
    c.at(1, 0).attrs |= attr::Underline | attr::Bold | attr::Italic;
    c.at(2, 0) = rungCell(steel(), 2);
    c.at(2, 0).attrs |= attr::Underline;
    const Canvas out = glowed(c, GlowBrush(steel(), 2, 2, false));
    REQUIRE(rungOf(steel(), out.at(1, 0)) == 11);
    CHECK((out.at(1, 0).attrs & attr::Formatting) == (attr::Underline | attr::Bold | attr::Italic));
    // as a cell of the stroke's own ramp keeps it
    REQUIRE(rungOf(steel(), out.at(2, 0)) == 10);
    CHECK((out.at(2, 0).attrs & attr::Formatting) == attr::Underline);
}

TEST_CASE("one glow stroke changes a cell once, the same way every time", "[glow]") {
    const Canvas c = lamps(16, 8, {{{4, 3}, 12}, {{5, 3}, 12}, {{11, 5}, 11}});
    BrushSettings s;
    s.size = 3;
    for (const bool keep : {false, true}) {
        const GlowBrush glow(steel(), 3, 2, keep);
        const auto stroke = [&] {
            Stroke st(c, glow, s);
            for (int x = 0; x < 16; ++x)
                st.addDab({x, 2 + x % 4});
            for (int x = 15; x >= 0; --x)
                st.addDab({x, 5 - x % 4});
            return st.edit();
        };
        const CellEdit a = stroke(), b = stroke();
        CHECK(a.changes == b.changes);
        CHECK_FALSE(a.changes.empty());
        for (const CellChange& ch : a.changes) {
            const auto was = rungOf(steel(), ch.before), now = rungOf(steel(), ch.after);
            REQUIRE(was);
            REQUIRE(now);
            CHECK(*now > *was);
        }
    }
}

TEST_CASE("the glow keeps to the selection and the alpha lock", "[glow]") {
    const Canvas c = lamps(11, 5, {{{5, 2}, 12}});
    const GlowBrush glow(steel(), 2, 2, false);
    StrokeOptions o;
    o.selection = std::make_shared<const Mask>(Mask::rect(11, 5, 0, 0, 4, 4));  // left of the lamp
    CHECK(rungs(glowed(c, glow, o)) ==
          "...........\n"
          "...........\n"
          "...abc.....\n"
          "...........\n"
          "...........\n");
    Canvas t = c;
    t.at(4, 2).transparent = true;
    StrokeOptions locked;
    locked.lockTransparent = true;
    const Canvas out = glowed(t, glow, locked);
    CHECK(out.at(4, 2) == t.at(4, 2));
    CHECK(rungOf(steel(), out.at(6, 2)) == 11);
}

TEST_CASE("the lint-aware glow adds no finding on any ramp, iCE or mirror", "[glow][lint][symmetry]") {
    // 200 random scenes and strokes on each named ramp, cycling iCE on and
    // off and no mirror, mirror X, Y and both: after every dab the stroke
    // adds no ladder finding to its start, and every cell it changed is the
    // cell the glow gives it on the start
    constexpr int W = 24, H = 12;
    std::mt19937 rng(2026121042);
    const auto pick = [&](int lo, int hi) { return bwtest::uniformInt(rng, lo, hi); };
    const SymmetryMode modes[4] = {SymmetryMode::None, SymmetryMode::MirrorX, SymmetryMode::MirrorY,
                                   SymmetryMode::MirrorXY};
    int failed = 0, kept = 0, offered = 0, strokes = 0, plainFindings = 0;
    std::string first;
    for (const Ramp& ramp : namedRamps())
        for (int k = 0; k < 200; ++k) {
            ++strokes;
            const Canvas start = scene(rng, ramp, W, H);
            StrokeOptions o;
            o.ice = k % 2;
            o.symmetry = {modes[k / 2 % 4]};
            BrushSettings s;
            s.size = pick(1, 12);
            s.tip = pick(0, 1) ? Tip::Round : Tip::Square;
            const int reach = pick(kMinGlowReach, kMaxGlowReach), source = pick(1, 3);
            const GlowBrush glow(ramp, reach, source, true), plain(ramp, reach, source, false);
            Stroke st(start, glow, s, o), sp(start, plain, s, o);
            const Stroke probe(start, plain, s, StrokeOptions{.ice = o.ice});
            int x = pick(0, W - 1), y = pick(0, H - 1);
            std::ostringstream trail;
            std::string failure;
            for (int i = 0, n = pick(1, 8); i < n && failure.empty(); ++i) {
                const bool join = i == 0 || pick(0, 4) != 0;
                if (!join) {
                    x = pick(0, W - 1);
                    y = pick(0, H - 1);
                }
                st.addDab({x, y}, join);
                sp.addDab({x, y}, join);
                trail << "(" << x << "," << y << (join ? "" : " new") << ") ";
                const Canvas now = st.preview();
                if (const auto found = lintAdded(start, now, ramp); !found.empty())
                    failure = "dab " + std::to_string(i) + " added " + found.front();
                for (const auto& [cx, cy] : changedCells(start, now))
                    if (failure.empty()) {
                        const auto want = plain.paintCell(probe, cx, cy, 1.0);
                        if (!want || !(*want == now.at(cx, cy)))
                            failure = "dab " + std::to_string(i) + " changed (" + std::to_string(cx) + "," +
                                      std::to_string(cy) + ") to a cell the glow doesn't give it";
                    }
                x = std::clamp(x + pick(-4, 4), 0, W - 1);
                y = std::clamp(y + pick(-3, 3), 0, H - 1);
            }
            if (o.symmetry.mode == SymmetryMode::None) {
                kept += int(changedCells(start, st.preview()).size());
                offered += int(changedCells(start, sp.preview()).size());
                plainFindings += !lintAdded(start, sp.preview(), ramp).empty();
            }
            if (!failure.empty() && failed++ == 0) {
                std::ostringstream out;
                out << ramp.name << " stroke " << k << ": ice " << o.ice << " symmetry " << int(o.symmetry.mode)
                    << " reach " << reach << " source " << source << " size " << s.size << "\n"
                    << trail.str() << "\n"
                    << failure << "\n"
                    << rungs(start, ramp) << "\n"
                    << rungs(st.preview(), ramp);
                first = out.str();
            }
        }
    INFO(failed << " of " << strokes << " strokes failed; with no mirror the glow lit " << kept << " cells of the "
                << offered << " it lights without the guard, which added a finding in " << plainFindings
                << " strokes\n"
                << first);
    CHECK(failed == 0);
    CHECK(strokes == 200 * int(namedRamps().size()));
    CHECK(offered > 0);
    // the guard gives way where it must, not everywhere
    CHECK(kept > offered / 2);
    CHECK(kept <= offered);
}

TEST_CASE("the glow keeps a symmetric canvas symmetric under a mirror with the guard", "[glow][symmetry]") {
    std::mt19937 rng(2026121043);
    const auto pick = [&](int lo, int hi) { return bwtest::uniformInt(rng, lo, hi); };
    const SymmetryMode modes[3] = {SymmetryMode::MirrorX, SymmetryMode::MirrorY, SymmetryMode::MirrorXY};
    int failed = 0, any = 0;
    std::string first;
    for (int k = 0; k < 300; ++k) {
        const SymmetryMode mode = modes[k % 3];
        const int W = pick(12, 28), H = pick(6, 13);
        const bool mx = mode != SymmetryMode::MirrorY, my = mode != SymmetryMode::MirrorX;
        const Canvas start = scene(rng, steel(), W, H, mx, my);
        StrokeOptions o;
        o.ice = pick(0, 1);
        o.symmetry = {mode};
        BrushSettings s;
        s.size = pick(1, 8);
        s.tip = pick(0, 1) ? Tip::Round : Tip::Square;
        const GlowBrush glow(steel(), pick(1, 6), pick(1, 3), true);
        Stroke st(start, glow, s, o);
        bool broke = false;
        std::ostringstream trail;
        for (int i = pick(1, 5); i > 0 && !broke; --i) {
            const Dab d{pick(-1, W), pick(-1, H)};
            trail << "(" << d.x << "," << d.y << ") ";
            st.addDab(d, pick(0, 1));
            broke = !orbitsWhole(start, st.preview(), o.symmetry);
        }
        any += !changedCells(start, st.preview()).empty();
        if (broke && failed++ == 0) {
            std::ostringstream m;
            m << "stroke " << k << ": mode " << int(mode) << " " << W << "x" << H << "\n"
              << trail.str() << "\n"
              << rungs(start) << "\n"
              << rungs(st.preview());
            first = m.str();
        }
    }
    INFO(failed << " of 300 strokes broke symmetry; " << any << " lit something\n" << first);
    CHECK(failed == 0);
    CHECK(any > 30);
}

TEST_CASE("under Mirror X without the guard each copy glows from its own side", "[glow][symmetry]") {
    StrokeOptions mirrorX;
    mirrorX.symmetry = {SymmetryMode::MirrorX};
    const GlowBrush open(steel(), 2, 2, false);
    // a lamp on the left, nothing across the mirror: lit as with no mirror
    const Canvas one = lamps(20, 5, {{{4, 2}, 12}});
    const std::string alone = rungs(glowed(one, open));
    CHECK(alone ==
          "....................\n"
          "....b...............\n"
          "..abcba.............\n"
          "....b...............\n"
          "....................\n");
    CHECK(rungs(glowed(one, open, mirrorX)) == alone);
    // a dab on the empty side reaches the lamp through its image
    BrushSettings s;
    s.size = 7;
    s.tip = Tip::Square;
    Stroke st(one, open, s, mirrorX);
    st.addDab({15, 2});
    CHECK(rungs(st.preview()) == alone);
}

TEST_CASE("under Mirror X with the guard a cell glows only with its whole orbit", "[glow][symmetry]") {
    StrokeOptions mirrorX;
    mirrorX.symmetry = {SymmetryMode::MirrorX};
    const GlowBrush kept(steel(), 2, 2, true);
    const Canvas one = lamps(20, 5, {{{4, 2}, 12}});
    CHECK(!changedCells(one, glowed(one, kept)).empty());
    CHECK(changedCells(one, glowed(one, kept, mirrorX)).empty());
    // a mirrored pair of lamps: both glow, mirror images of each other
    const Canvas pair = lamps(20, 5, {{{4, 2}, 12}, {{15, 2}, 12}});
    CHECK(rungs(glowed(pair, kept, mirrorX)) ==
          "....................\n"
          "....b..........b....\n"
          "..abcba......abcba..\n"
          "....b..........b....\n"
          "....................\n");
}
