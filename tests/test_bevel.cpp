// Bevel brush (PLAN §10, "Detail"): a hard-edged form shaded as planes,
// a lit edge on the side facing the light and a dark one on the far side.

#include "portable_random.h"
#include "blockwright/brush.h"
#include "blockwright/brushes/bevel.h"
#include "blockwright/brushes/detail.h"
#include "blockwright/brushes/shading.h"
#include "blockwright/halfblock.h"
#include "blockwright/lint.h"
#include "blockwright/ramp.h"
#include "blockwright/selection.h"
#include "blockwright/shapes.h"

#include <iostream>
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

constexpr Compass kLights[] = {Compass::N, Compass::NE, Compass::E, Compass::SE,
                               Compass::S, Compass::SW, Compass::W, Compass::NW};

Ramp steel() { return *findRamp("steel"); }  // k K w W

constexpr int kMid = 6;  // a rung of steel with room up and down

// A canvas of `w` × `h` with the cells `in` says are in the shape at rung
// kMid of steel, and black elsewhere.
template <class In>
Canvas shape(int w, int h, In in) {
    Canvas c(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (in(x, y))
                c.at(x, y) = rungCell(steel(), kMid);
    return c;
}

// One stroke: a square dab over the whole canvas.
Canvas bevelled(const Canvas& c, const Brush& b, const StrokeOptions& o = {}) {
    BrushSettings s;
    s.size = kMaxBrushSize;
    Stroke st(c, b, s, o);
    st.addDab({c.width() / 2, c.height() / 2});
    return st.preview();
}

// The way each cell went: '+' a rung up, '-' a rung down, 'o' in the shape
// and kept, '.' off it; '?' anything else.
std::string steps(const Canvas& before, const Canvas& after, const Ramp& ramp = steel()) {
    std::string out;
    for (int y = 0; y < after.height(); ++y) {
        for (int x = 0; x < after.width(); ++x) {
            const auto a = rungOf(ramp, before.at(x, y)), b = rungOf(ramp, after.at(x, y));
            if (before.at(x, y) == after.at(x, y))
                out += a && *a > 0 ? 'o' : '.';
            else if (a && b && *b == *a + 1)
                out += '+';
            else if (a && b && *b == *a - 1)
                out += '-';
            else
                out += '?';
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

// The light's way along each axis, as the rules read it.
Point toward(Compass light) {
    const auto [lx, ly] = compassVector(light);
    return {lx > 0 ? 1 : lx < 0 ? -1 : 0, ly > 0 ? 1 : ly < 0 ? -1 : 0};
}

// The step char for an edge cell with outside on the sides given, by the
// rules' order: the light's vertical side, the far one, then its
// horizontal side and the far one.
char expected(Compass light, bool top, bool bottom, bool left, bool right) {
    const auto [lx, ly] = toward(light);
    if (ly && (ly < 0 ? top : bottom))
        return '+';
    if (ly && (ly < 0 ? bottom : top))
        return '-';
    if (lx && (lx < 0 ? left : right))
        return '+';
    if (lx && (lx < 0 ? right : left))
        return '-';
    return 'o';
}

// Every changed cell of `out` with its mirror orbit under `sym` changed
// whole, each image to its rung.
bool orbitsWhole(const Canvas& start, const Canvas& out, const Symmetry& sym, const Ramp& ramp) {
    for (const auto& [x, y] : changedCells(start, out))
        for (const Dab& o : symmetryDabs(sym, Dab{x, y}, out.width(), out.height()))
            if (out.at(o.x, o.y) == start.at(o.x, o.y) || rungOf(ramp, out.at(o.x, o.y)) != rungOf(ramp, out.at(x, y)))
                return false;
    return true;
}

// What `after` adds to the ladder-lint findings of `before`.
std::vector<std::string> lintAdded(const Canvas& before, const Canvas& after, const Ramp& ramp) {
    std::vector<std::pair<int, int>> changed;
    for (const auto& p : changedCells(before, after))
        changed.push_back(p);
    std::vector<std::string> out;
    for (const auto& f : lint::addedFindingsOnce(before, after, ramp, changed))
        out.push_back(f.message);
    return out;
}

// A rung written with a bright background: a shade the other way round
// (K▓w as w░K), a bright solid colour as a space on it. Other cells as
// they are.
Cell brightBackground(Cell c) {
    if (c.ch == U'░' || c.ch == U'▒' || c.ch == U'▓') {
        c.ch = c.ch == U'░' ? U'▓' : c.ch == U'▓' ? U'░' : U'▒';
        std::swap(c.fg, c.bg);
    } else if (c.ch == kFullBlock && c.fg.index >= 8) {
        c.ch = U' ';
        c.bg = c.fg;
    }
    return c;
}

// Random shaded shapes on black for `ramp`: one to three filled rectangles
// and ellipses of half-block pixels (so their rims have fringes), the full
// cells shaded flat, graded or at random; about one full cell in eight is
// then written with a bright background and one in eight blinks, in some
// canvases. With `mx` and `my` the shapes and the rungs are mirrored left
// to right and top to bottom.
Canvas shapes(std::mt19937& rng, const Ramp& ramp, int W, int H, bool mx = false, bool my = false) {
    const auto pick = [&](int lo, int hi) { return bwtest::uniformInt(rng, lo, hi); };
    Pixels px;
    for (int i = 0, n = pick(1, 3); i < n; ++i) {
        int x0 = pick(-2, W + 1), x1 = pick(-2, W + 1), y0 = pick(-2, 2 * H + 1), y1 = pick(-2, 2 * H + 1);
        if (x0 > x1)
            std::swap(x0, x1);
        if (y0 > y1)
            std::swap(y0, y1);
        const Pixels p = pick(0, 1) ? ellipseShape(x0, y0, x1, y1, true, W, 2 * H) : rectShape(x0, y0, x1, y1, true, W, 2 * H);
        px.insert(px.end(), p.begin(), p.end());
    }
    for (size_t i = 0, n = px.size(); i < n; ++i) {
        const auto [x, py] = px[i];
        if (mx)
            px.push_back({W - 1 - x, py});
        if (my)
            px.push_back({x, 2 * H - 1 - py});
        if (mx && my)
            px.push_back({W - 1 - x, 2 * H - 1 - py});
    }
    const std::uint8_t ink = ramp.colours[size_t(pick(1, int(ramp.colours.size()) - 1))];
    Canvas c(W, H);
    plotPixels(c, px, Color::indexed(ink)).apply(c);
    const int kind = pick(0, 2), top = ramp.topRung();
    const int flat = pick(1, top), from = pick(1, std::max(1, top / 2)), every = pick(1, 3), way = pick(0, 3);
    std::vector<int> noise(size_t(W) * H), odd(size_t(W) * H);
    for (int& g : noise)
        g = pick(1, top);
    const bool odds = pick(0, 1);
    for (int& v : odd)
        v = odds ? pick(0, 7) : 2;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const Cell& was = c.at(x, y);
            if (!(was.ch == U' ' && was.bg.index == ink) && was.ch != kFullBlock)
                continue;
            const int sx = mx ? std::min(x, W - 1 - x) : x, sy = my ? std::min(y, H - 1 - y) : y;
            const int along = way == 0 ? sx : way == 1 ? sy : way == 2 ? sx + sy : sx + H - sy;
            const int g = kind == 0 ? flat : kind == 1 ? std::min(top, from + along / every) : noise[size_t(sy) * W + sx];
            Cell cell = rungCell(ramp, g);
            if (const int v = odd[size_t(sy) * W + sx]; v == 0)
                cell = brightBackground(cell);
            else if (v == 1)
                cell.attrs |= attr::Blink;
            c.at(x, y) = cell;
        }
    return c;
}

} // namespace

TEST_CASE("a rectangle under a north-west light is lit top and left and dark bottom and right", "[bevel]") {
    const Canvas c = shape(12, 8, [](int x, int y) { return x >= 2 && x <= 9 && y >= 2 && y <= 5; });
    const BevelBrush bevel(steel(), Compass::NW, 1, false);
    CHECK(steps(c, bevelled(c, bevel)) ==
          "............\n"
          "............\n"
          "..++++++++..\n"
          "..+oooooo-..\n"
          "..+oooooo-..\n"
          "..--------..\n"
          "............\n"
          "............\n");
    // from the north only the top and bottom; from the east only the sides
    CHECK(steps(c, bevelled(c, BevelBrush(steel(), Compass::N, 1, false))) ==
          "............\n"
          "............\n"
          "..++++++++..\n"
          "..oooooooo..\n"
          "..oooooooo..\n"
          "..--------..\n"
          "............\n"
          "............\n");
    CHECK(steps(c, bevelled(c, BevelBrush(steel(), Compass::E, 1, false))) ==
          "............\n"
          "............\n"
          "..-oooooo+..\n"
          "..-oooooo+..\n"
          "..-oooooo+..\n"
          "..-oooooo+..\n"
          "............\n"
          "............\n");
}

TEST_CASE("a rectangle under each of the eight lights steps its edges by the rules' order", "[bevel]") {
    const int x0 = 2, x1 = 10, y0 = 1, y1 = 6;
    const Canvas c = shape(13, 8, [&](int x, int y) { return x >= x0 && x <= x1 && y >= y0 && y <= y1; });
    for (const Compass light : kLights) {
        std::string want;
        for (int y = 0; y < c.height(); ++y) {
            for (int x = 0; x < c.width(); ++x)
                want += x < x0 || x > x1 || y < y0 || y > y1 ? '.' : expected(light, y == y0, y == y1, x == x0, x == x1);
            want += '\n';
        }
        INFO("light " << int(light));
        CHECK(steps(c, bevelled(c, BevelBrush(steel(), light, 1, false))) == want);
        // with the lint guard, the lit edge stays and the dark edge gives
        // way where the two would make the 9 × 6 face a ladder with its
        // middle rung too wide (more than 3 cells both ways)
        // (a dark cell that adds no finding, at a corner, may stay)
        const Canvas kept = bevelled(c, BevelBrush(steel(), light, 1, true));
        const std::string guarded = steps(c, kept);
        CHECK(lintAdded(c, kept, steel()).empty());
        int dark = 0;
        for (size_t i = 0; i < want.size(); ++i) {
            CHECK((guarded[i] == want[i] || (want[i] == '-' && guarded[i] == 'o')));
            dark += guarded[i] == '-';
        }
        CHECK(dark <= 2);
    }
    // a face 3 cells across between its edges is no ladder: both edges stay
    const Canvas small = shape(9, 7, [](int x, int y) { return x >= 2 && x <= 6 && y >= 1 && y <= 5; });
    for (const Compass light : kLights) {
        INFO("light " << int(light));
        CHECK(steps(small, bevelled(small, BevelBrush(steel(), light, 1, true))) ==
              steps(small, bevelled(small, BevelBrush(steel(), light, 1, false))));
    }
}

TEST_CASE("a 45-degree bar's lit edge is a 4-connected stair with no lone lit cell", "[bevel]") {
    // Bars three and four cells wide, falling (\) and rising (/), running
    // off the canvas top and bottom so they have no ends: every lit cell has
    // a lit neighbour across a side, under each light
    constexpr int W = 20, H = 10;
    int lit = 0;
    for (const int thick : {3, 4})
        for (const bool falling : {true, false}) {
            const Canvas c = shape(W, H, [&](int x, int y) {
                const int d = falling ? x - y - 3 : x + y - (H + 3);
                return d >= 0 && d < thick;
            });
            for (const Compass light : kLights) {
                const Canvas out = bevelled(c, BevelBrush(steel(), light, 1, false));
                const std::string map = steps(c, out);
                INFO("thick " << thick << (falling ? " falling" : " rising") << " light " << int(light) << "\n" << map);
                const auto at = [&](int x, int y) {
                    return x >= 0 && y >= 0 && x < W && y < H ? map[size_t(y) * (W + 1) + x] : '.';
                };
                CHECK(map.find('?') == std::string::npos);
                // the top and bottom rows run off the canvas, where there
                // is no outside: only the rows between are read
                const auto inner = [&](int x, int y) { return y >= 1 && y <= H - 2 ? at(x, y) : '.'; };
                for (int y = 1; y <= H - 2; ++y) {
                    bool down = false, here = false, below = false;
                    for (int x = 0; x < W; ++x) {
                        if (inner(x, y) != '+')
                            continue;
                        ++lit;
                        here = true;
                        down = down || inner(x, y + 1) == '+';
                        CHECK((inner(x - 1, y) == '+' || inner(x + 1, y) == '+' || inner(x, y - 1) == '+' ||
                               inner(x, y + 1) == '+'));
                    }
                    for (int x = 0; x < W; ++x)
                        below = below || inner(x, y + 1) == '+';
                    // one stair: a lit row joins the next lit row across a side
                    if (here && below)
                        CHECK(down);
                }
                // each row has the same steps, shifted along the bar
                const int shift = falling ? 1 : -1;
                for (int y = 2; y <= H - 2; ++y)
                    for (int x = 0; x < W; ++x)
                        if (x - shift >= 0 && x - shift < W)
                            CHECK(at(x, y) == at(x - shift, y - 1));
            }
        }
    CHECK(lit > 0);
}


TEST_CASE("a falling and a rising bar under a north-west light", "[bevel]") {
    // rows 1-3 (rows 0 and 4 run off the canvas): falling (\), the top
    // two cells of each row lit and the underside dark; rising (/), the
    // upper-left two lit and the lower-right dark
    const auto rows = [](const std::string& map) { return map.substr(11, 33); };
    const Canvas f = shape(10, 5, [](int x, int y) { return x - y >= 2 && x - y <= 4; });
    CHECK(rows(steps(f, bevelled(f, BevelBrush(steel(), Compass::NW, 1, false)))) ==
          "...-++....\n"
          "....-++...\n"
          ".....-++..\n");
    const Canvas r = shape(10, 5, [](int x, int y) { return x + y >= 4 && x + y <= 6; });
    CHECK(rows(steps(r, bevelled(r, BevelBrush(steel(), Compass::NW, 1, false)))) ==
          "...++-....\n"
          "..++-.....\n"
          ".++-......\n");
}

TEST_CASE("an L shape and a ring step their inner edges by the same rules", "[bevel]") {
    const BevelBrush bevel(steel(), Compass::NW, 1, false);
    // a ring: the hole's top wall faces down (dark), its bottom wall up
    // (lit), its left wall faces right (dark), its right wall left (lit)
    const Canvas ring = shape(14, 10, [](int x, int y) {
        const bool block = x >= 2 && x <= 11 && y >= 1 && y <= 8, hole = x >= 5 && x <= 8 && y >= 4 && y <= 5;
        return block && !hole;
    });
    CHECK(steps(ring, bevelled(ring, bevel)) ==
          "..............\n"
          "..++++++++++..\n"
          "..+oooooooo-..\n"
          "..+o------o-..\n"
          "..+o-....+o-..\n"
          "..+o-....+o-..\n"
          "..+o++++++o-..\n"
          "..+oooooooo-..\n"
          "..----------..\n"
          "..............\n");
    // an L: the upright's right side dark, the arm's top lit, the inner
    // corner's cell lit by its diagonal (above comes before right)
    const Canvas ell = shape(12, 9, [](int x, int y) {
        return (x >= 2 && x <= 4 && y >= 1 && y <= 7) || (x >= 2 && x <= 10 && y >= 5 && y <= 7);
    });
    CHECK(steps(ell, bevelled(ell, bevel)) ==
          "............\n"
          "..+++.......\n"
          "..+o-.......\n"
          "..+o-.......\n"
          "..+o-.......\n"
          "..+o+++++++.\n"
          "..+ooooooo-.\n"
          "..---------.\n"
          "............\n");
}

TEST_CASE("width 2 steps a second ring inside the first", "[bevel]") {
    const Canvas c = shape(14, 10, [](int x, int y) { return x >= 2 && x <= 11 && y >= 1 && y <= 8; });
    CHECK(steps(c, bevelled(c, BevelBrush(steel(), Compass::NW, 2, false))) ==
          "..............\n"
          "..++++++++++..\n"
          "..+++++++++-..\n"
          "..++oooooo--..\n"
          "..++oooooo--..\n"
          "..++oooooo--..\n"
          "..++oooooo--..\n"
          "..+---------..\n"
          "..----------..\n"
          "..............\n");
    // width is clamped to 1-2
    CHECK(BevelBrush(steel(), Compass::NW, 0).width() == 1);
    CHECK(BevelBrush(steel(), Compass::NW, 5).width() == 2);
}

TEST_CASE("the bevel leaves fringes, the ground and cells off the ladder alone", "[bevel]") {
    // a block whose top row is ▄ fringes: the fringes keep their colours,
    // and the full row below them is the lit edge
    Canvas c = shape(8, 5, [](int x, int y) { return x >= 1 && x <= 6 && y >= 2 && y <= 3; });
    for (int x = 1; x <= 6; ++x) {
        Cell f;
        f.ch = kLowerHalf;
        f.fg = Color::indexed(Grey);
        c.at(x, 1) = f;
    }
    // a glyph off the ladder sits inside nothing
    Cell g;
    g.ch = U'x';
    g.fg = Color::indexed(Grey);
    c.at(7, 4) = g;
    const Canvas out = bevelled(c, BevelBrush(steel(), Compass::N, 1, false));
    for (int x = 1; x <= 6; ++x) {
        CHECK(out.at(x, 1) == c.at(x, 1));
        CHECK(rungOf(steel(), out.at(x, 2)) == kMid + 1);
        CHECK(rungOf(steel(), out.at(x, 3)) == kMid - 1);
    }
    CHECK(out.at(7, 4) == c.at(7, 4));
    // the dark step stops above the ground: a rung-1 edge stays rung 1
    const Canvas low = [] {
        Canvas k(6, 4);
        for (int y = 1; y <= 2; ++y)
            for (int x = 1; x <= 4; ++x)
                k.at(x, y) = rungCell(steel(), 1);
        return k;
    }();
    const Canvas lowOut = bevelled(low, BevelBrush(steel(), Compass::N, 1, false));
    for (int x = 1; x <= 4; ++x) {
        CHECK(rungOf(steel(), lowOut.at(x, 1)) == 2);
        CHECK(lowOut.at(x, 2) == low.at(x, 2));
    }
}

TEST_CASE("a shape running off the canvas has no bevel at the frame", "[bevel]") {
    const Canvas c = shape(6, 4, [](int, int) { return true; });
    CHECK(changedCells(c, bevelled(c, BevelBrush(steel(), Compass::NW, 2, false))).empty());
}

TEST_CASE("bevelStep reads the canvas as the brush does", "[bevel]") {
    const Canvas c = shape(12, 8, [](int x, int y) { return x >= 2 && x <= 9 && y >= 2 && y <= 5; });
    for (const Compass light : kLights) {
        const Canvas out = bevelled(c, BevelBrush(steel(), light, 1, false));
        for (int y = 0; y < c.height(); ++y)
            for (int x = 0; x < c.width(); ++x) {
                const int step = bevelStep(c, steel(), x, y, light);
                const auto before = rungOf(steel(), c.at(x, y)), after = rungOf(steel(), out.at(x, y));
                CHECK((step == 0 ? out.at(x, y) == c.at(x, y) : *after == *before + step));
            }
    }
}

TEST_CASE("one stroke steps a cell once, the same way every time", "[bevel]") {
    const Canvas c = shape(12, 8, [](int x, int y) { return x >= 2 && x <= 9 && y >= 2 && y <= 5; });
    const BevelBrush bevel(steel(), Compass::NW);
    BrushSettings s;
    s.size = 3;
    const auto stroke = [&] {
        Stroke st(c, bevel, s);
        for (int x = 0; x < 12; ++x)
            st.addDab({x, 2 + x % 4});
        for (int x = 11; x >= 0; --x)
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
        CHECK(std::abs(*now - *was) == 1);
    }
}

TEST_CASE("the bevel keeps to the selection and the alpha lock", "[bevel]") {
    const Canvas c = shape(12, 8, [](int x, int y) { return x >= 2 && x <= 9 && y >= 2 && y <= 5; });
    const BevelBrush bevel(steel(), Compass::NW, 1, false);
    StrokeOptions o;
    o.selection = std::make_shared<const Mask>(Mask::rect(12, 8, 0, 0, 5, 7));  // the left half
    const Canvas out = bevelled(c, bevel, o), all = bevelled(c, bevel);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 12; ++x)
            CHECK(out.at(x, y) == (x <= 5 ? all.at(x, y) : c.at(x, y)));
    // the selection doesn't change what is outside: the cells beside it
    // keep their bevel
    CHECK(rungOf(steel(), out.at(5, 2)) == kMid + 1);
    CHECK(out.at(5, 3) == c.at(5, 3));
    // the alpha lock: the outside transparent, the shape opaque; the bevel
    // writes the same, and leaves every transparent cell as it is
    Canvas t = c;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 12; ++x)
            if (!rungOf(steel(), t.at(x, y)) || *rungOf(steel(), t.at(x, y)) == 0)
                t.at(x, y).transparent = true;
    StrokeOptions lock;
    lock.lockTransparent = true;
    const Canvas locked = bevelled(t, bevel, lock);
    CHECK(changedCells(t, locked) == changedCells(c, all));
    for (const auto& [x, y] : changedCells(t, locked))
        CHECK_FALSE(locked.at(x, y).transparent);
}

TEST_CASE("the lint-aware bevel adds no finding on any ramp, iCE or mirror", "[bevel][lint][symmetry]") {
    // 200 random shaded shapes and strokes on each named ramp, cycling iCE
    // on and off and no mirror, mirror X, Y and both (25 strokes for each),
    // lit from all eight points: after every dab the stroke adds no ladder
    // finding to its start, and every cell it changed is one bevelStep
    // steps on the start, that way
    constexpr int W = 24, H = 12;
    std::mt19937 rng(2026121040);
    const auto pick = [&](int lo, int hi) { return bwtest::uniformInt(rng, lo, hi); };
    const SymmetryMode modes[4] = {SymmetryMode::None, SymmetryMode::MirrorX, SymmetryMode::MirrorY,
                                   SymmetryMode::MirrorXY};
    int failed = 0, stepped = 0, offered = 0, strokes = 0;
    std::string first;
    for (const Ramp& ramp : namedRamps())
        for (int k = 0; k < 200; ++k) {
            ++strokes;
            const Canvas start = shapes(rng, ramp, W, H);
            const Compass light = kLights[pick(0, 7)];
            StrokeOptions o;
            o.ice = k % 2;
            o.symmetry = {modes[k / 2 % 4]};
            BrushSettings s;
            s.size = pick(1, 12);
            s.tip = pick(0, 1) ? Tip::Round : Tip::Square;
            const int width = pick(1, 2);
            const BevelBrush bevel(ramp, light, width, true), plain(ramp, light, width, false);
            Stroke st(start, bevel, s, o), sp(start, plain, s, o);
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
                const Canvas kept = st.preview();
                if (const auto found = lintAdded(start, kept, ramp); !found.empty())
                    failure = "dab " + std::to_string(i) + " added " + found.front();
                for (const auto& [cx, cy] : changedCells(start, kept))
                    if (failure.empty()) {
                        const int step = bevelStep(start, ramp, cx, cy, light, width, o.ice);
                        const auto want = step ? stepRung(ramp, start.at(cx, cy), step, o.ice) : std::nullopt;
                        if (!want || !(*want == kept.at(cx, cy)))
                            failure = "dab " + std::to_string(i) + " changed (" + std::to_string(cx) + "," +
                                      std::to_string(cy) + "), which bevelStep doesn't step that way";
                    }
                x = std::clamp(x + pick(-4, 4), 0, W - 1);
                y = std::clamp(y + pick(-3, 3), 0, H - 1);
            }
            // the guard's share is read off the strokes with no mirror: under
            // one the plain bevel stamps every copy on its own, the guarded
            // one only whole orbits
            if (o.symmetry.mode == SymmetryMode::None) {
                stepped += int(changedCells(start, st.preview()).size());
                offered += int(changedCells(start, sp.preview()).size());
            }
            if (!failure.empty() && failed++ == 0) {
                std::ostringstream out;
                out << ramp.name << " stroke " << k << ": light " << int(light) << " ice " << o.ice << " symmetry "
                    << int(o.symmetry.mode) << " width " << width << " size " << s.size << " tip " << int(s.tip)
                    << "\n"
                    << trail.str() << "\n"
                    << failure << "\n"
                    << steps(start, st.preview(), ramp);
                first = out.str();
            }
        }
    INFO(failed << " of " << strokes << " strokes failed; with no mirror the bevel stepped " << stepped
                << " cells of the " << offered << " it steps without the lint guard\n"
                << first);
    CHECK(failed == 0);
    CHECK(strokes == 200 * int(namedRamps().size()));
    // the guard gives way where it must, not everywhere
    CHECK(stepped > offered / 4);
    CHECK(stepped < offered);
}

TEST_CASE("the bevel keeps a symmetric canvas symmetric under a mirror", "[bevel][symmetry]") {
    // 300 random mirror strokes over shapes mirrored the same way, with the
    // lint guard: after every dab each cell stepped has every image the
    // mirror makes of it stepped to the same rung (without the guard each
    // copy is bevelled by the one light, so a mirrored pair is two shapes
    // lit alike, not mirror images: below)
    std::mt19937 rng(2026121041);
    const auto pick = [&](int lo, int hi) { return bwtest::uniformInt(rng, lo, hi); };
    const SymmetryMode modes[3] = {SymmetryMode::MirrorX, SymmetryMode::MirrorY, SymmetryMode::MirrorXY};
    int failed = 0, any = 0;
    std::string first;
    for (int k = 0; k < 300; ++k) {
        const SymmetryMode mode = modes[k % 3];
        const int W = pick(12, 28), H = pick(6, 13);
        const bool mx = mode != SymmetryMode::MirrorY, my = mode != SymmetryMode::MirrorX;
        const Canvas start = shapes(rng, steel(), W, H, mx, my);
        const Compass light = kLights[pick(0, 7)];
        StrokeOptions o;
        o.ice = pick(0, 1);
        o.symmetry = {mode};
        BrushSettings s;
        s.size = pick(1, 8);
        s.tip = pick(0, 1) ? Tip::Round : Tip::Square;
        const BevelBrush bevel(steel(), light, pick(1, 2), true);
        Stroke st(start, bevel, s, o);
        bool broke = false;
        std::ostringstream trail;
        for (int i = pick(1, 5); i > 0 && !broke; --i) {
            const Dab d{pick(-1, W), pick(-1, H)};
            trail << "(" << d.x << "," << d.y << ") ";
            st.addDab(d, pick(0, 1));
            broke = !orbitsWhole(start, st.preview(), o.symmetry, steel());
        }
        any += !changedCells(start, st.preview()).empty();
        if (broke && failed++ == 0) {
            std::ostringstream m;
            m << "stroke " << k << ": mode " << int(mode) << " light " << int(light) << " " << W << "x" << H << "\n"
              << trail.str() << "\n"
              << steps(start, st.preview());
            first = m.str();
        }
    }
    INFO(failed << " of 300 strokes broke symmetry; " << any << " stepped something\n" << first);
    CHECK(failed == 0);
    CHECK(any > 30);
}


TEST_CASE("under Mirror X without the guard each copy gets its own bevel, as the rim light's does", "[bevel][symmetry]") {
    StrokeOptions mirrorX;
    mirrorX.symmetry = {SymmetryMode::MirrorX};
    const BevelBrush open(steel(), Compass::NW, 1, false);
    // a block on one side, its mirror image ground: bevelled as with no mirror
    const Canvas one = shape(20, 8, [](int x, int y) { return x >= 1 && x <= 6 && y >= 1 && y <= 6; });
    const std::string alone = steps(one, bevelled(one, open));
    CHECK(alone ==
          "....................\n"
          ".++++++.............\n"
          ".+oooo-.............\n"
          ".+oooo-.............\n"
          ".+oooo-.............\n"
          ".+oooo-.............\n"
          ".------.............\n"
          "....................\n");
    CHECK(steps(one, bevelled(one, open, mirrorX)) == alone);
    // a dab on the empty side reaches the block through its image
    {
        BrushSettings s;
        s.size = 9;
        s.tip = Tip::Square;
        Stroke st(one, open, s, mirrorX);
        st.addDab({16, 3});
        CHECK(changedCells(one, st.preview()).size() == 20);
        CHECK(steps(one, st.preview()) == alone);
    }
    // the rim light under the same mirror lights cells too
    CHECK(!changedCells(one, bevelled(one, RimLightBrush(steel(), Compass::NW, false), mirrorX)).empty());
    // a centred block keeps its side edges: the same light on both halves
    const Canvas mid = shape(20, 8, [](int x, int y) { return x >= 5 && x <= 14 && y >= 1 && y <= 6; });
    const std::string centred = steps(mid, bevelled(mid, open));
    CHECK(centred ==
          "....................\n"
          ".....++++++++++.....\n"
          ".....+oooooooo-.....\n"
          ".....+oooooooo-.....\n"
          ".....+oooooooo-.....\n"
          ".....+oooooooo-.....\n"
          ".....----------.....\n"
          "....................\n");
    CHECK(steps(mid, bevelled(mid, open, mirrorX)) == centred);
    // a mirrored pair: both blocks lit from the north-west, not mirror images
    const Canvas pair = shape(20, 8, [](int x, int y) { return (x >= 1 && x <= 6) || (x >= 13 && x <= 18) ? y >= 1 && y <= 6 : false; });
    CHECK(steps(pair, bevelled(pair, open, mirrorX)) ==
          "....................\n"
          ".++++++......++++++.\n"
          ".+oooo-......+oooo-.\n"
          ".+oooo-......+oooo-.\n"
          ".+oooo-......+oooo-.\n"
          ".+oooo-......+oooo-.\n"
          ".------......------.\n"
          "....................\n");
}

TEST_CASE("under Mirror X with the guard a cell steps only with its whole orbit", "[bevel][symmetry]") {
    // the documented limit (PLAN §10), the rim light's rule under its guard
    StrokeOptions mirrorX;
    mirrorX.symmetry = {SymmetryMode::MirrorX};
    const BevelBrush kept(steel(), Compass::NW, 1, true);
    const Canvas one = shape(20, 8, [](int x, int y) { return x >= 1 && x <= 6 && y >= 1 && y <= 6; });
    CHECK(!changedCells(one, bevelled(one, kept)).empty());
    CHECK(changedCells(one, bevelled(one, kept, mirrorX)).empty());
    CHECK(changedCells(one, bevelled(one, RimLightBrush(steel(), Compass::NW, true), mirrorX)).empty());
    // a centred block: the top and bottom step, the sides (lit left, dark
    // right in one orbit) stay
    const Canvas mid = shape(20, 8, [](int x, int y) { return x >= 5 && x <= 14 && y >= 1 && y <= 6; });
    const std::string got = steps(mid, bevelled(mid, kept, mirrorX));
    const auto row = [&](int y) { return got.substr(size_t(y) * 21, 20); };
    CHECK(row(1) == ".....++++++++++.....");
    for (int y = 2; y <= 5; ++y) {
        INFO("row " << y);
        CHECK(row(y) == ".....oooooooooo.....");
    }
}

TEST_CASE("on a solid block with no shade glyph the guard keeps the one-glyph rule", "[bevel]") {
    // steel's steps either way from a solid w are both ░, the one glyph
    // the lint refuses a piece's shading to be made of
    const Canvas c = shape(24, 12, [](int x, int y) { return x >= 5 && x <= 18 && y >= 3 && y <= 8; });
    Canvas solid = c;
    for (int y = 3; y <= 8; ++y)
        for (int x = 5; x <= 18; ++x)
            solid.at(x, y) = rungCell(steel(), 8);
    const Canvas open = bevelled(solid, BevelBrush(steel(), Compass::NW, 1, false));
    CHECK(changedCells(solid, open).size() == 2 * (14 + 6) - 4);
    const Canvas kept = bevelled(solid, BevelBrush(steel(), Compass::NW));
    CHECK(lintAdded(solid, kept, steel()).empty());
    CHECK(changedCells(solid, kept).size() <= 3);
}
