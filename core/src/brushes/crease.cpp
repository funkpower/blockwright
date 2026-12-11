#include "blockwright/brushes/crease.h"

#include "blockwright/brushes/guard.h"
#include "blockwright/brushes/shading.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <tuple>
#include <vector>

namespace bw {

namespace {

using Pos = std::pair<int, int>;  // (x, y)

// How far back and on the path the fold's way at a cell is read.
constexpr int kReach = 2;

// The share of the way across the fold the light has to come from for the
// fold to have a dark side: under it the light runs along the fold.
constexpr double kAlong = 0.2;

bool beside4(const Pos& a, const Pos& b) {
    return std::abs(a.first - b.first) + std::abs(a.second - b.second) == 1;
}

} // namespace

CreaseCells creaseCells(const std::vector<Pos>& steps, Compass light) {
    std::vector<Pos> path;
    for (const Pos& p : steps)
        if (path.empty() || path.back() != p)
            path.push_back(p);
    CreaseCells out;
    std::set<Pos> ridge;
    for (const Pos& p : path)
        if (ridge.insert(p).second)
            out.ridge.push_back(p);
    const int n = int(path.size());
    if (n < 2)
        return out;
    const auto [lx, ly] = compassVector(light);
    // Each ridge cell's trough cell, with the dark side's unit normal there.
    struct Candidate {
        int i;
        Pos at;
        double nx, ny;
    };
    std::vector<Candidate> found;
    for (int i = 0; i < n; ++i) {
        // The fold's way here: across a window centred on the cell, or at an
        // end or where the stroke doubles back, the way in or else the way out.
        const auto span = [&](int from, int to) {
            return std::pair{double(path[to].first - path[from].first), double(path[to].second - path[from].second)};
        };
        const int k = std::min({kReach, i, n - 1 - i});
        auto [dx, dy] = span(i - k, i + k);
        if (dx == 0 && dy == 0)
            std::tie(dx, dy) = span(std::max(0, i - kReach), i);
        if (dx == 0 && dy == 0)
            std::tie(dx, dy) = span(i, std::min(n - 1, i + kReach));
        const double len = std::hypot(dx, dy);
        if (len == 0)
            continue;
        double nx = -dy / len, ny = dx / len;
        const double dot = nx * lx + ny * ly;
        if (std::abs(dot) < kAlong)
            continue;
        if (dot > 0)
            nx = -nx, ny = -ny;
        // the nearest of the eight neighbours that way
        const double a8 = std::round(std::atan2(ny, nx) / (std::numbers::pi / 4)) * (std::numbers::pi / 4);
        const int ox = int(std::lround(std::cos(a8))), oy = int(std::lround(std::sin(a8)));
        const Pos t{path[i].first + ox, path[i].second + oy};
        if (!ridge.count(t))
            found.push_back({i, t, nx, ny});
    }
    std::set<Pos> seen;
    const auto add = [&](const Pos& p) {
        if (!ridge.count(p) && seen.insert(p).second)
            out.trough.push_back(p);
    };
    for (size_t k = 0; k < found.size(); ++k) {
        const Candidate& to = found[k];
        if (k > 0 && to.i - found[k - 1].i <= kReach) {
            const Candidate& from = found[k - 1];
            const int ddx = to.at.first - from.at.first, ddy = to.at.second - from.at.second;
            if (std::abs(ddx) == 1 && std::abs(ddy) == 1) {
                // a corner: the corner cell off the ridge, the one further to
                // the dark side when both are
                const Pos c1{from.at.first, to.at.second}, c2{to.at.first, from.at.second};
                const auto depth = [&](const Pos& p) { return p.first * from.nx + p.second * from.ny; };
                const bool ok1 = !ridge.count(c1), ok2 = !ridge.count(c2);
                if (ok1 && (!ok2 || depth(c1) >= depth(c2)))
                    add(c1);
                else if (ok2)
                    add(c2);
            } else if (std::abs(ddx) + std::abs(ddy) > 1) {
                const auto line = line4(from.at.first, from.at.second, to.at.first, to.at.second);
                for (size_t j = 1; j + 1 < line.size(); ++j)
                    add(line[j]);
            }
        }
        add(to.at);
    }
    return out;
}

CreaseBrush::CreaseBrush(Ramp ramp, Compass light, int strength, bool inkTrough, bool keepLint)
    : ramp_(std::move(ramp)), light_(light),
      strength_(std::clamp(strength, kMinCreaseStrength, kMaxCreaseStrength)), inkTrough_(inkTrough),
      keepLint_(keepLint) {}

void CreaseBrush::dab(Stroke& stroke, const Dab& d, int, double) const {
    // A Pixels layer's cells can't hold a rung (the tool refuses the layer).
    if (stroke.options().pixelLayer)
        return;
    struct State {
        std::vector<std::vector<std::vector<Pos>>> paths;  // per image, its folds
        std::map<Pos, Cell> written;  // the cells the crease holds changed now
        std::set<Pos> refused;        // wanted, and refused by the guard
        std::optional<StrokeLint> guard;
        std::optional<Canvas> next;
    };
    auto& slot = stroke.brushState();
    if (!slot)
        slot = std::make_shared<State>();
    State& st = *static_cast<State*>(slot.get());

    const size_t image = size_t(std::max(0, d.image));
    if (st.paths.size() <= image)
        st.paths.resize(image + 1);
    auto& folds = st.paths[image];
    const Pos at{d.x, d.y};
    if (!folds.empty() && folds.back().back() == at)
        return;
    if (folds.empty() || !beside4(folds.back().back(), at))
        folds.emplace_back();
    folds.back().push_back(at);

    const Canvas& c = stroke.canvas();
    const int W = c.width(), H = c.height();
    // Under a mirror the stroke stamps each point's images in turn (Stroke::
    // addDab); with the guard on the crease is judged once the last of them
    // has its path, so each cell is judged with its images.
    const Symmetry& sym = stroke.options().symmetry;
    const bool mirror =
        sym.mode == SymmetryMode::MirrorX || sym.mode == SymmetryMode::MirrorY || sym.mode == SymmetryMode::MirrorXY;
    if (keepLint_ && mirror && d.image != (sym.mode == SymmetryMode::MirrorXY ? 3 : 1))
        return;

    // The crease as the whole path now has it: each cell's new value and
    // which part it is (1 the ridge, -1 the trough), from the stroke's start.
    const bool ice = stroke.options().ice;
    std::vector<CreaseCells> parts;
    std::set<Pos> ridges;
    for (const auto& imageFolds : st.paths)
        for (const auto& fold : imageFolds) {
            parts.push_back(creaseCells(fold, light_));
            ridges.insert(parts.back().ridge.begin(), parts.back().ridge.end());
        }
    std::map<Pos, std::pair<Cell, int>> want;
    const auto plan = [&](const Pos& p, int part) {
        if (want.count(p) || !stroke.paintable(p.first, p.second))
            return;
        const Cell& was = c.at(p.first, p.second);
        const int steps = part > 0 ? 1 : inkTrough_ ? INT_MIN : -strength_;
        const auto out = stepRung(ramp_, was, steps, ice);
        if (out && !(*out == was))
            want.emplace(p, std::pair{*out, part});
    };
    for (const auto& part : parts)
        for (const Pos& p : part.ridge)
            plan(p, 1);
    for (const auto& part : parts)
        for (const Pos& p : part.trough)
            if (!ridges.count(p))
                plan(p, -1);

    // What differs from what the stroke holds: new values, and cells to put
    // back (part 0) that the crease no longer takes.
    struct Change {
        Pos at;
        Cell cell;
        int part;
    };
    std::vector<Change> changes;
    for (const auto& [p, w] : want) {
        const auto it = st.written.find(p);
        if (it == st.written.end() || !(it->second == w.first))
            changes.push_back({p, w.first, w.second});
    }
    for (const auto& [p, cell] : st.written)
        if (!want.count(p))
            changes.push_back({p, c.at(p.first, p.second), 0});
    for (auto it = st.refused.begin(); it != st.refused.end();)
        it = want.count(*it) ? std::next(it) : st.refused.erase(it);

    const auto write = [&](const Change& ch) {
        stroke.set(ch.at.first, ch.at.second, ch.cell);
        if (ch.part == 0)
            st.written.erase(ch.at);
        else
            st.written[ch.at] = ch.cell;
        st.refused.erase(ch.at);
    };
    if (!keepLint_) {
        for (const Change& ch : changes)
            write(ch);
        return;
    }
    if (!st.guard) {
        st.guard.emplace(c, ramp_);
        st.next = c;
    }
    // A cell with its images under the mirror, itself first.
    const auto orbit = [&](const Pos& p) {
        std::vector<Pos> out{p};
        if (mirror)
            for (const Dab& o : symmetryDabs(sym, Dab{p.first, p.second}, W, H))
                if (std::find(out.begin(), out.end(), Pos{o.x, o.y}) == out.end())
                    out.push_back({o.x, o.y});
        return out;
    };
    // The cells of `cells` grouped with their images that are in it too, so
    // a cell and its mirror images are kept or refused as one.
    const auto grouped = [&](const std::vector<Pos>& cells) {
        const std::set<Pos> in(cells.begin(), cells.end());
        std::set<Pos> seen;
        std::vector<std::vector<Pos>> out;
        for (const Pos& p : cells) {
            if (seen.count(p))
                continue;
            out.emplace_back();
            for (const Pos& q : orbit(p))
                if (in.count(q) && seen.insert(q).second)
                    out.back().push_back(q);
        }
        return out;
    };
    // A cell refused before is offered again only beside a cell offered anew.
    std::set<Pos> fresh;
    for (const Change& ch : changes)
        if (!st.refused.count(ch.at))
            fresh.insert(ch.at);
    const auto nearFresh = [&](const Pos& p) {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if ((dx || dy) && fresh.count({p.first + dx, p.second + dy}))
                    return true;
        return false;
    };
    // The ridge first, then the trough and the cells put back on what it
    // left: where the two together would add a finding, the ridge stays.
    for (const bool ridgePass : {true, false}) {
        std::map<Pos, const Change*> offered;
        std::vector<Pos> order;
        for (const Change& ch : changes)
            if ((ch.part > 0) == ridgePass && (fresh.count(ch.at) || nearFresh(ch.at))) {
                offered.emplace(ch.at, &ch);
                order.push_back(ch.at);
            }
        if (order.empty())
            continue;
        const auto members = grouped(order);
        std::vector<std::vector<GuardedCell>> groups;
        for (const auto& m : members) {
            groups.emplace_back();
            for (const Pos& p : m)
                groups.back().push_back({p, offered.at(p)->cell});
        }
        const std::vector<char> kept = keepGroups(*st.guard, *st.next, groups);
        for (size_t g = 0; g < members.size(); ++g)
            for (const Pos& p : members[g]) {
                if (kept[g])
                    write(*offered.at(p));
                else if (offered.at(p)->part != 0)
                    st.refused.insert(p);
            }
    }
    // A cell the guard refused keeps what an earlier dab wrote there, which
    // the crease may no longer want (a trough the stroke has turned onto, or
    // one it has left): it goes back to the stroke's start, with its images.
    // Where that would add a finding, cells the stroke holds changed go back
    // with it, the nearest the guard points at first: those at and beside
    // the findings that block the put-back, then the ring around what goes
    // back, then those two cells off it, then those on the rows and columns
    // within two of it (as far as the guard reads), each only when the one
    // before adds no cell. Only when none adds a cell does every cell the
    // stroke holds changed go back, which is the start itself and adds
    // nothing. A cell is never left at a value the crease as the path now
    // has it doesn't give it.
    const auto stale = [&] {
        std::vector<Pos> out;
        for (const auto& [p, cell] : st.written)
            if (const auto it = want.find(p); it == want.end() || !(it->second.first == cell))
                out.push_back(p);
        return out;
    };
    const auto takeBack = [&](const std::vector<Pos>& cells) {
        for (const Pos& p : cells) {
            stroke.set(p.first, p.second, c.at(p.first, p.second));
            st.written.erase(p);
            if (want.count(p))
                st.refused.insert(p);
        }
    };
    if (const auto left = stale(); !left.empty()) {
        const auto members = grouped(left);
        std::vector<std::vector<GuardedCell>> groups;
        for (const auto& m : members) {
            groups.emplace_back();
            for (const Pos& p : m)
                groups.back().push_back({p, c.at(p.first, p.second)});
        }
        const std::vector<char> kept = keepGroups(*st.guard, *st.next, groups);
        for (size_t g = 0; g < members.size(); ++g)
            if (kept[g])
                takeBack(members[g]);
    }
    if (const auto left = stale(); !left.empty()) {
        // the region as one group, so a cell and its images go back together
        const auto tryRegion = [&](const std::set<Pos>& region) {
            const std::vector<Pos> cells(region.begin(), region.end());
            for (const Pos& p : cells)
                st.next->at(p.first, p.second) = c.at(p.first, p.second);
            auto found = st.guard->judge(*st.next, cells);
            if (found.empty()) {
                st.guard->keep();
                takeBack(cells);
            } else
                for (const Pos& p : cells)
                    st.next->at(p.first, p.second) = st.guard->canvas().at(p.first, p.second);
            return found;
        };
        std::set<Pos> region(left.begin(), left.end());
        const auto hold = [&](int x, int y) {
            for (const Pos& q : orbit({x, y}))
                if (st.written.count(q))
                    region.insert(q);
        };
        const auto around = [&](int reach) {
            for (const Pos& p : std::vector<Pos>(region.begin(), region.end()))
                for (int dy = -reach; dy <= reach; ++dy)
                    for (int dx = -reach; dx <= reach; ++dx)
                        hold(p.first + dx, p.second + dy);
        };
        for (;;) {
            const auto found = tryRegion(region);
            if (found.empty())
                break;
            const size_t was = region.size();
            // at and beside the findings: a skip's two cells and a wide
            // rung's run with the cells around them, or the cell itself
            for (const auto& f : found) {
                const bool span = f.kind == lint::LadderFinding::Kind::RungSkip ||
                                  f.kind == lint::LadderFinding::Kind::WideRung;
                const int x0 = span ? std::min(f.x, f.nx) : f.x, x1 = span ? std::max(f.x, f.nx) : f.x;
                const int y0 = span ? std::min(f.y, f.ny) : f.y, y1 = span ? std::max(f.y, f.ny) : f.y;
                for (int y = y0 - 1; y <= y1 + 1; ++y)
                    for (int x = x0 - 1; x <= x1 + 1; ++x)
                        hold(x, y);
            }
            if (region.size() == was)
                around(1);
            if (region.size() == was)
                around(2);
            if (region.size() == was) {
                std::set<int> rows, columns;
                for (const Pos& p : region)
                    for (int d = -2; d <= 2; ++d) {
                        rows.insert(p.second + d);
                        columns.insert(p.first + d);
                    }
                for (const auto& [p, cell] : st.written)
                    if (rows.count(p.second) || columns.count(p.first))
                        hold(p.first, p.second);
            }
            // no cell left to add: everything the stroke holds changed, the
            // start itself, which adds nothing
            if (region.size() == was) {
                for (const auto& [p, cell] : st.written)
                    region.insert(p);
                (void)tryRegion(region);
                break;
            }
        }
    }
}

} // namespace bw
