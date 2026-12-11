// Crease brush (PLAN §10, "Detail"): a fold as a one-cell lit ridge with a
// dark trough beside it on the side away from the light.
#include "portable_random.h"

#include "blockwright/brush.h"
#include "blockwright/brushes/crease.h"
#include "blockwright/brushes/shading.h"
#include "blockwright/lint.h"
#include "blockwright/ramp.h"

#include <cmath>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace bw;

namespace {

using Point = std::pair<int, int>;

Ramp steel() { return *findRamp("steel"); }
constexpr int kMid = 6;  // a rung of steel with room up and down

Canvas field(int w, int h, const Ramp& ramp = steel(), int rung = kMid) {
    Canvas c(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            c.at(x, y) = rungCell(ramp, rung);
    return c;
}

// One stroke through the points, joined.
Canvas creased(const Canvas& c, const Brush& b, const std::vector<Point>& points, const StrokeOptions& o = {}) {
    Stroke st(c, b, BrushSettings{}, o);
    for (const auto& [x, y] : points)
        st.addDab({x, y});
    return st.preview();
}

// The cells that went up a rung and those that went down, and anything else
// that changed.
struct Moved {
    std::set<Point> up, down, other;
};
Moved moved(const Canvas& before, const Canvas& after, const Ramp& ramp = steel(), int down = 1) {
    Moved m;
    for (int y = 0; y < after.height(); ++y)
        for (int x = 0; x < after.width(); ++x) {
            if (before.at(x, y) == after.at(x, y))
                continue;
            const auto a = rungOf(ramp, before.at(x, y)), b = rungOf(ramp, after.at(x, y));
            if (a && b && *b == *a + 1)
                m.up.insert({x, y});
            else if (a && b && *b == *a - down)
                m.down.insert({x, y});
            else
                m.other.insert({x, y});
        }
    return m;
}

std::set<Point> rowOf(int y, int x0, int x1) {
    std::set<Point> out;
    for (int x = x0; x <= x1; ++x)
        out.insert({x, y});
    return out;
}

bool connected4(const std::set<Point>& cells) {
    if (cells.empty())
        return true;
    std::set<Point> seen{*cells.begin()};
    std::vector<Point> todo{*cells.begin()};
    while (!todo.empty()) {
        const auto [x, y] = todo.back();
        todo.pop_back();
        for (const Point n : {Point{x + 1, y}, Point{x - 1, y}, Point{x, y + 1}, Point{x, y - 1}})
            if (cells.count(n) && seen.insert(n).second)
                todo.push_back(n);
    }
    return seen.size() == cells.size();
}

std::vector<std::string> lintAdded(const Canvas& before, const Canvas& after, const Ramp& ramp) {
    std::vector<std::pair<int, int>> changed;
    for (int y = 0; y < after.height(); ++y)
        for (int x = 0; x < after.width(); ++x)
            if (!(before.at(x, y) == after.at(x, y)))
                changed.push_back({x, y});
    std::vector<std::string> out;
    for (const auto& f : lint::addedFindingsOnce(before, after, ramp, changed))
        out.push_back(f.message);
    return out;
}

} // namespace

TEST_CASE("a horizontal crease under a north light: ridge a rung up, the row below a rung down", "[crease]") {
    const Canvas start = field(16, 9);
    const CreaseBrush crease(steel(), Compass::N, 1, false, false);
    const Moved m = moved(start, creased(start, crease, {{2, 4}, {12, 4}}));
    CHECK(m.up == rowOf(4, 2, 12));
    CHECK(m.down == rowOf(5, 2, 12));
    CHECK(m.other.empty());
}

TEST_CASE("the same crease under a south light puts the trough above", "[crease]") {
    const Canvas start = field(16, 9);
    const CreaseBrush crease(steel(), Compass::S, 1, false, false);
    const Moved m = moved(start, creased(start, crease, {{2, 4}, {12, 4}}));
    CHECK(m.up == rowOf(4, 2, 12));
    CHECK(m.down == rowOf(3, 2, 12));
    CHECK(m.other.empty());
}

TEST_CASE("a vertical crease puts the trough on the side away from the light", "[crease]") {
    const Canvas start = field(12, 12);
    std::set<Point> col4, col3, col5;
    for (int y = 2; y <= 9; ++y)
        col4.insert({4, y}), col3.insert({3, y}), col5.insert({5, y});
    for (const Compass light : {Compass::W, Compass::NW, Compass::SW}) {
        const Moved m = moved(start, creased(start, CreaseBrush(steel(), light, 1, false, false), {{4, 2}, {4, 9}}));
        CHECK(m.up == col4);
        CHECK(m.down == col5);
    }
    const Moved east = moved(start, creased(start, CreaseBrush(steel(), Compass::E, 1, false, false), {{4, 2}, {4, 9}}));
    CHECK(east.down == col3);
    // a light along the fold leaves it no dark side
    const Moved along = moved(start, creased(start, CreaseBrush(steel(), Compass::N, 1, false, false), {{4, 2}, {4, 9}}));
    CHECK(along.up == col4);
    CHECK(along.down.empty());
}

TEST_CASE("a 45-degree crease: ridge and trough are each a 4-connected stair", "[crease]") {
    const Canvas start = field(16, 16);
    for (const Compass light : {Compass::N, Compass::NE, Compass::E, Compass::S, Compass::SW, Compass::W}) {
        for (const auto& [from, to] : {std::pair{Point{2, 2}, Point{11, 11}}, std::pair{Point{2, 12}, Point{11, 3}}}) {
            const CreaseBrush crease(steel(), light, 1, false, false);
            const Moved m = moved(start, creased(start, crease, {from, to}));
            INFO("light " << int(light) << " from " << from.first << "," << from.second);
            CHECK(m.other.empty());
            CHECK(m.up.size() >= 19);
            // lit along the fold, from either end, it has no dark side
            const auto [lx, ly] = compassVector(light);
            const double fx = to.first - from.first, fy = to.second - from.second;
            if (std::abs(fx * ly - fy * lx) < 1e-9) {
                CHECK(m.down.empty());
                continue;
            }
            CHECK(m.down.size() >= 15);
            CHECK(connected4(m.up));
            CHECK(connected4(m.down));
            // the trough lies on the side away from the light
            double ridge = 0, trough = 0;
            for (const auto& [x, y] : m.up)
                ridge += x * lx + y * ly;
            for (const auto& [x, y] : m.down)
                trough += x * lx + y * ly;
            CHECK(trough / double(m.down.size()) < ridge / double(m.up.size()));
        }
    }
}

TEST_CASE("a shallow slant keeps its trough 4-connected across each step", "[crease]") {
    const Canvas start = field(24, 10);
    const CreaseBrush crease(steel(), Compass::NW, 1, false, false);
    const Moved m = moved(start, creased(start, crease, {{1, 2}, {20, 7}}));
    CHECK(m.other.empty());
    CHECK(connected4(m.up));
    CHECK(connected4(m.down));
    for (const auto& p : m.down)
        CHECK_FALSE(m.up.count(p));
}

TEST_CASE("creaseCells keeps the trough off the ridge and follows a turn", "[crease]") {
    // an L: east along y = 3, then south down x = 8, lit from the north-east
    std::vector<Point> path;
    for (int x = 2; x <= 8; ++x)
        path.push_back({x, 3});
    for (int y = 4; y <= 9; ++y)
        path.push_back({8, y});
    const CreaseCells cells = creaseCells(path, Compass::NE);
    const std::set<Point> ridge(cells.ridge.begin(), cells.ridge.end()), trough(cells.trough.begin(), cells.trough.end());
    CHECK(ridge.size() == path.size());
    for (const auto& p : trough)
        CHECK_FALSE(ridge.count(p));
    CHECK(connected4(trough));
    CHECK(trough.count({4, 4}));  // under the east-going leg
    CHECK(trough.count({7, 7}));  // west of the south-going leg
    // a single cell has no way, so no trough
    CHECK(creaseCells({{3, 3}}, Compass::N).trough.empty());
    CHECK(creaseCells({{3, 3}, {3, 3}}, Compass::N).ridge.size() == 1);
}

TEST_CASE("ink trough takes the trough to the ramp's darkest; strength 2 two rungs down", "[crease]") {
    const Canvas start = field(16, 9);
    {
        const Canvas out = creased(start, CreaseBrush(steel(), Compass::N, 1, true, false), {{2, 4}, {12, 4}});
        for (int x = 2; x <= 12; ++x) {
            CHECK(rungOf(steel(), out.at(x, 4)) == kMid + 1);
            CHECK(rungOf(steel(), out.at(x, 5)) == 0);
        }
    }
    {
        const Moved m = moved(start, creased(start, CreaseBrush(steel(), Compass::N, 2, false, false), {{2, 4}, {12, 4}}),
                              steel(), 2);
        CHECK(m.up == rowOf(4, 2, 12));
        CHECK(m.down == rowOf(5, 2, 12));
        CHECK(m.other.empty());
    }
    CHECK(CreaseBrush(steel(), Compass::N, 7).strength() == kMaxCreaseStrength);
    CHECK(CreaseBrush(steel(), Compass::N, 0).strength() == kMinCreaseStrength);
}

TEST_CASE("the crease changes only cells on the ramp and keeps to the selection and the alpha lock", "[crease]") {
    Canvas start = field(16, 9);
    start.at(5, 4).ch = U'A';  // text
    start.at(7, 5).ch = U'B';
    const CreaseBrush crease(steel(), Compass::N, 1, false, false);
    {
        const Canvas out = creased(start, crease, {{2, 4}, {12, 4}});
        CHECK(out.at(5, 4) == start.at(5, 4));
        CHECK(out.at(7, 5) == start.at(7, 5));
        CHECK(rungOf(steel(), out.at(6, 4)) == kMid + 1);
    }
    {
        StrokeOptions o;
        o.selection = std::make_shared<const Mask>(Mask::rect(16, 9, 0, 0, 7, 8));  // the left half
        const Moved m = moved(start, creased(start, crease, {{2, 4}, {12, 4}}, o));
        for (const auto& [x, y] : m.up)
            CHECK(x <= 7);
        for (const auto& [x, y] : m.down)
            CHECK(x <= 7);
        CHECK(m.up.count({4, 4}));
    }
    {
        Canvas holes = field(16, 9);
        holes.at(6, 5).transparent = true;
        StrokeOptions o;
        o.lockTransparent = true;
        const Canvas out = creased(holes, crease, {{2, 4}, {12, 4}}, o);
        CHECK(out.at(6, 5) == holes.at(6, 5));
    }
}

TEST_CASE("one stroke steps a cell once, and the trough at the head follows the stroke", "[crease]") {
    const Canvas start = field(16, 12);
    const CreaseBrush crease(steel(), Compass::N, 1, false, false);
    // back and forth along one row: each cell steps once
    const Moved m = moved(start, creased(start, crease, {{2, 4}, {12, 4}, {3, 4}, {10, 4}}));
    CHECK(m.up == rowOf(4, 2, 12));
    CHECK(m.down == rowOf(5, 2, 12));
    CHECK(m.other.empty());
    // the stroke turns down at its end: the head's provisional trough is
    // put back where the turn moves it, and the edit holds no stray cell
    Stroke st(start, crease, BrushSettings{});
    st.addDab({2, 4});
    st.addDab({8, 4});
    st.addDab({8, 9});
    const Moved turned = moved(start, st.preview());
    CHECK(turned.other.empty());
    CHECK(connected4(turned.up));
    CHECK(connected4(turned.down));
    const CellEdit edit = st.edit();
    std::set<Point> inEdit;
    for (const auto& e : edit.changes)
        inEdit.insert({e.x, e.y});
    std::set<Point> all = turned.up;
    all.insert(turned.down.begin(), turned.down.end());
    CHECK(inEdit == all);
}

TEST_CASE("the lint-aware crease adds no finding on any ramp, iCE or mirror", "[crease][lint][symmetry]") {
    // 200 random strokes on each named ramp over flat fields and gradients,
    // cycling iCE on and off and no mirror, mirror X, Y and both, lit from
    // all eight points: after every dab the stroke adds no ladder finding
    // to its start
    constexpr int W = 24, H = 12;
    constexpr Compass kLights[] = {Compass::N, Compass::NE, Compass::E, Compass::SE,
                                   Compass::S, Compass::SW, Compass::W, Compass::NW};
    std::mt19937 rng(2026121043);
    const auto pick = [&](int lo, int hi) { return bwtest::uniformInt(rng, lo, hi); };
    const SymmetryMode modes[4] = {SymmetryMode::None, SymmetryMode::MirrorX, SymmetryMode::MirrorY,
                                   SymmetryMode::MirrorXY};
    int failed = 0, strokes = 0, stepped = 0, offered = 0;
    std::string first;
    for (const Ramp& ramp : namedRamps())
        for (int k = 0; k < 200; ++k) {
            ++strokes;
            Canvas start(W, H);
            const int kind = pick(0, 2), top = ramp.topRung();
            const int flat = pick(0, top), run = pick(1, 4);
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const int r = kind == 0 ? flat : kind == 1 ? x / run : y / run;
                    start.at(x, y) = rungCell(ramp, std::min(r, top));
                }
            const Compass light = kLights[pick(0, 7)];
            StrokeOptions o;
            o.ice = k % 2;
            o.symmetry = {modes[k / 2 % 4]};
            const int strength = pick(1, 2);
            const bool ink = pick(0, 3) == 0;
            const CreaseBrush crease(ramp, light, strength, ink, true), plain(ramp, light, strength, ink, false);
            Stroke st(start, crease, BrushSettings{}, o), sp(start, plain, BrushSettings{}, o);
            int x = pick(0, W - 1), y = pick(0, H - 1);
            std::ostringstream trail;
            std::string failure;
            for (int i = 0, n = pick(1, 6); i < n && failure.empty(); ++i) {
                const bool join = i == 0 || pick(0, 4) != 0;
                if (!join) {
                    x = pick(0, W - 1);
                    y = pick(0, H - 1);
                }
                st.addDab({x, y}, join);
                sp.addDab({x, y}, join);
                trail << "(" << x << "," << y << (join ? "" : " new") << ") ";
                if (const auto found = lintAdded(start, st.preview(), ramp); !found.empty())
                    failure = "dab " + std::to_string(i) + " added " + found.front();
                x = std::clamp(x + pick(-8, 8), 0, W - 1);
                y = std::clamp(y + pick(-5, 5), 0, H - 1);
            }
            stepped += int(st.edit().changes.size());
            offered += int(sp.edit().changes.size());
            if (!failure.empty() && failed++ == 0) {
                std::ostringstream out;
                out << ramp.name << " stroke " << k << ": light " << int(light) << " ice " << o.ice << " symmetry "
                    << int(o.symmetry.mode) << "\n"
                    << trail.str() << "\n"
                    << failure;
                first = out.str();
            }
        }
    INFO(failed << " of " << strokes << " strokes failed; the crease changed " << stepped << " cells of the "
                << offered << " it changes without the guard\n"
                << first);
    CHECK(failed == 0);
    CHECK(strokes == 200 * int(namedRamps().size()));
    // the guard gives way where it must, not everywhere
    CHECK(stepped > offered / 5);
    CHECK(stepped < offered);
}

TEST_CASE("keep the lint clean: a ridge cell never ends darker, and nothing changes outside the plan", "[crease][lint]") {
    // the stroke turns onto cells an earlier dab wrote as trough: where the
    // guard refuses the ridge there, the cell goes back to its start
    const Ramp fire = *findRamp("fire");
    Canvas start(24, 12);
    for (int y = 0; y < 12; ++y)
        for (int x = 0; x < 24; ++x)
            start.at(x, y) = rungCell(fire, std::min(x / 4, fire.topRung()));
    const CreaseBrush crease(fire, Compass::S, 1, false, true);
    Stroke st(start, crease, BrushSettings{});
    st.addDab({17, 4});
    st.addDab({12, 2});
    const Canvas out = st.preview();
    CHECK(*rungOf(fire, out.at(16, 3)) == 4);
    CHECK(*rungOf(fire, out.at(16, 3)) >= *rungOf(fire, start.at(16, 3)));
    CHECK(out.at(16, 1) == start.at(16, 1));
}

TEST_CASE("keep the lint clean under Mirror X keeps a symmetric canvas symmetric", "[crease][lint][symmetry]") {
    const Ramp fire = *findRamp("fire");
    Canvas start(24, 12);
    for (int y = 0; y < 12; ++y)
        for (int x = 0; x < 24; ++x)
            start.at(x, y) = rungCell(fire, fire.topRung());
    StrokeOptions o;
    o.symmetry = {SymmetryMode::MirrorX};
    const CreaseBrush crease(fire, Compass::S, 1, false, true);
    Stroke st(start, crease, BrushSettings{}, o);
    st.addDab({5, 4});
    st.addDab({9, 4});
    const Canvas out = st.preview();
    for (int x = 5; x <= 7; ++x)
        CHECK(out.at(x, 3) == out.at(23 - x, 3));
}

TEST_CASE("keep the lint clean leaves each cell at its start or at the crease's value, and a mirror symmetric",
          "[crease][lint][symmetry]") {
    // random turning strokes on every named ramp: with the guard on each
    // cell ends as it started or as the guard-off crease of the same stroke
    // has it, and under Mirror X with a north or south light (Mirror Y with
    // an east or west one) a symmetric canvas stays symmetric
    constexpr int W = 24, H = 12;
    std::mt19937 rng(2026121094);
    const auto pick = [&](int lo, int hi) { return bwtest::uniformInt(rng, lo, hi); };
    int outside = 0, asymmetric = 0, mirrored = 0, strokes = 0;
    std::string first;
    for (const Ramp& ramp : namedRamps())
        for (int k = 0; k < 120; ++k) {
            ++strokes;
            const bool mirror = k % 2;
            const bool alongX = pick(0, 1);
            Canvas start(W, H);
            const int kind = pick(0, 2), top = ramp.topRung(), flat = pick(0, top), run = pick(1, 4);
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    // symmetric about the mirror's axis when there is one
                    const int mx = mirror && alongX ? std::min(x, W - 1 - x) : x;
                    const int my = mirror && !alongX ? std::min(y, H - 1 - y) : y;
                    const int r = kind == 0 ? flat : kind == 1 ? mx / run : my / run;
                    start.at(x, y) = rungCell(ramp, std::min(r, top));
                }
            const Compass light = mirror ? (alongX ? (pick(0, 1) ? Compass::N : Compass::S)
                                                   : (pick(0, 1) ? Compass::E : Compass::W))
                                         : Compass(pick(0, 7));
            StrokeOptions o;
            o.ice = pick(0, 1);
            if (mirror) {
                o.symmetry = {alongX ? SymmetryMode::MirrorX : SymmetryMode::MirrorY};
                ++mirrored;
            }
            const int strength = pick(1, 2);
            const bool ink = pick(0, 3) == 0;
            const CreaseBrush guarded(ramp, light, strength, ink, true), plain(ramp, light, strength, ink, false);
            Stroke st(start, guarded, BrushSettings{}, o), sp(start, plain, BrushSettings{}, o);
            std::ostringstream trail;
            int x = pick(0, W - 1), y = pick(0, H - 1);
            for (int i = 0, n = pick(2, 6); i < n; ++i) {
                st.addDab({x, y});
                sp.addDab({x, y});
                trail << "(" << x << "," << y << ") ";
                x = std::clamp(x + pick(-7, 7), 0, W - 1);
                y = std::clamp(y + pick(-4, 4), 0, H - 1);
            }
            const Canvas out = st.preview(), plan = sp.preview();
            bool bad = false, skew = false;
            for (int cy = 0; cy < H; ++cy)
                for (int cx = 0; cx < W; ++cx) {
                    if (!(out.at(cx, cy) == start.at(cx, cy)) && !(out.at(cx, cy) == plan.at(cx, cy)))
                        bad = true;
                    if (mirror && !(out.at(cx, cy) == (alongX ? out.at(W - 1 - cx, cy) : out.at(cx, H - 1 - cy))))
                        skew = true;
                }
            outside += bad;
            asymmetric += skew;
            if ((bad || skew) && first.empty())
                first = ramp.name + " stroke " + std::to_string(k) + ": " + trail.str() + (bad ? "outside" : "asymmetric");
        }
    INFO(outside << " strokes left a cell outside the plan, " << asymmetric << " of " << mirrored
                 << " mirrored strokes asymmetric\n"
                 << first);
    CHECK(outside == 0);
    CHECK(asymmetric == 0);
    CHECK(strokes == 120 * int(namedRamps().size()));
}

TEST_CASE("a fold that turns a corner bridges the gap its trough would leave", "[crease]") {
    // light NE, the fold runs west and turns north: the trough cells at the
    // turn are two apart, and the cell between them joins them
    const auto c = creaseCells({{10, 10}, {9, 10}, {9, 9}, {9, 8}}, Compass::NE);
    const std::set<Point> trough(c.trough.begin(), c.trough.end());
    CHECK(trough.count({8, 10}));
    CHECK(connected4(trough));
    CHECK(trough == std::set<Point>{{9, 11}, {8, 11}, {8, 10}, {8, 9}, {8, 8}});
}

namespace {

// A ramp's rungs across the canvas, two columns (or `run`) a rung.
Canvas columns(const Ramp& ramp, int run, int w = 24, int h = 12) {
    Canvas c(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            c.at(x, y) = rungCell(ramp, std::min(x / run, ramp.topRung()));
    return c;
}

} // namespace

TEST_CASE("keep the lint clean judges the ridge first: where ridge and trough clash the ridge stays",
          "[crease][lint]") {
    // a vertical fold lit from the SE across grass two columns a rung: the
    // ridge cell's step and the trough cell's beside it would add a finding
    // together; each alone adds none
    const Ramp grass = *findRamp("grass");
    const Canvas start = columns(grass, 2);
    const CreaseBrush crease(grass, Compass::SE, 1, false, true);
    const Canvas out = creased(start, crease, {{11, 10}, {11, 9}});
    CHECK(*rungOf(grass, out.at(11, 9)) == 6);  // the ridge, a rung up
    CHECK(out.at(10, 9) == start.at(10, 9));    // its trough cell refused
}

TEST_CASE("keep the lint clean offers a refused cell again only beside a cell the stroke changes anew",
          "[crease][lint]") {
    // the ridge cell at (4, 11) is refused at its own dab; the dabs after it
    // change no cell beside it, so it isn't judged again and stays as it
    // was, though by the stroke's end it could step
    const Ramp fire = *findRamp("fire");
    const Canvas start = columns(fire, 2);
    const CreaseBrush crease(fire, Compass::SE, 1, false, true);
    const Canvas out = creased(start, crease, {{2, 11}, {7, 11}});
    CHECK(out.at(4, 11) == start.at(4, 11));
    CHECK(*rungOf(fire, out.at(3, 11)) == *rungOf(fire, start.at(3, 11)) + 1);
}

TEST_CASE("keep the lint clean: a put-back takes back the cells near it, not the whole stroke", "[crease][lint]") {
    // diagonal bands three cells wide on toxic, lit from the west. The third
    // dab runs along row 5; (13..15,9) are four rows off it, the crease wants
    // them as it did after the second dab, and keeping them adds no finding
    const Ramp toxic = *findRamp("toxic");
    Canvas start(24, 12);
    for (int y = 0; y < 12; ++y)
        for (int x = 0; x < 24; ++x)
            start.at(x, y) = rungCell(toxic, ((x + y) / 3) % (toxic.topRung() + 1));
    const CreaseBrush guarded(toxic, Compass::W, 1, false, true), plain(toxic, Compass::W, 1, false, false);
    Stroke st(start, guarded, BrushSettings{}), sp(start, plain, BrushSettings{});
    for (const auto& [x, y] : std::vector<std::pair<int, int>>{{14, 10}, {8, 5}, {16, 5}}) {
        st.addDab({x, y});
        sp.addDab({x, y});
    }
    const Canvas out = st.preview(), plan = sp.preview();
    for (int x = 13; x <= 15; ++x)
        CHECK(out.at(x, 9) == plan.at(x, 9));
}

TEST_CASE("keep the lint clean keeps most of a long stroke on repeating bands", "[crease][lint]") {
    // a long random walk over diagonal bands three cells wide that wrap the
    // ramp: a put-back the guard refuses takes back the cells near it, not
    // the whole stroke, so the guarded stroke ends with a good share of the
    // cells the guard-off crease changes at the crease's value (over a third
    // here; reverting the whole stroke kept 9% on fire and 4% on steel),
    // and adds no finding
    constexpr int W = 120, H = 60;
    for (const char* name : {"fire", "steel"}) {
        const Ramp ramp = *findRamp(name);
        Canvas start(W, H);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                start.at(x, y) = rungCell(ramp, ((x + y) / 3) % (ramp.topRung() + 1));
        const CreaseBrush guarded(ramp, Compass::SE, 1, false, true), plain(ramp, Compass::SE, 1, false, false);
        Stroke st(start, guarded, BrushSettings{}), sp(start, plain, BrushSettings{});
        std::mt19937 rng(2026121195);
        int x = W / 2, y = H / 2;
        for (int i = 0; i < 200; ++i) {
            st.addDab({x, y});
            sp.addDab({x, y});
            x = std::clamp(x + bwtest::uniformInt(rng, -8, 8), 0, W - 1);
            y = std::clamp(y + bwtest::uniformInt(rng, -8, 8), 0, H - 1);
        }
        const Canvas out = st.preview(), plan = sp.preview();
        int planned = 0, kept = 0;
        for (int cy = 0; cy < H; ++cy)
            for (int cx = 0; cx < W; ++cx)
                if (!(plan.at(cx, cy) == start.at(cx, cy))) {
                    ++planned;
                    kept += out.at(cx, cy) == plan.at(cx, cy);
                }
        INFO(name << ": " << kept << " of " << planned << " planned cells kept");
        REQUIRE(planned > 1000);
        CHECK(lintAdded(start, out, ramp).empty());
        CHECK(kept * 4 >= planned);
    }
}

