#include "blockwright/brushes/bevel.h"

#include "blockwright/brushes/detail.h"
#include "blockwright/brushes/guard.h"
#include "blockwright/brushes/shading.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <vector>

namespace bw {

namespace {

// The light's way along each axis: -1 from the left or the top, 1 from the
// right or the bottom, 0 along neither.
std::pair<int, int> lightSigns(Compass light) {
    switch (light) {
    case Compass::N: return {0, -1};
    case Compass::NE: return {1, -1};
    case Compass::E: return {1, 0};
    case Compass::SE: return {1, 1};
    case Compass::S: return {0, 1};
    case Compass::SW: return {-1, 1};
    case Compass::W: return {-1, 0};
    case Compass::NW: return {-1, -1};
    }
    return {0, 0};
}

// The shape's cells the bevel can step: in it and not a fringe.
bool full(const Canvas& c, const Ramp& ramp, int x, int y, bool ice) {
    return c.contains(x, y) && inShape(ramp, c.at(x, y), ice) && !isFringe(ramp, c.at(x, y), ice);
}

// Outside: on the canvas and not a cell the bevel can step (off the shape,
// or a fringe). Off the canvas is not outside.
bool outside(const Canvas& c, const Ramp& ramp, int x, int y, bool ice) {
    return c.contains(x, y) && !full(c, ramp, x, y, ice);
}

// Whether a full cell has a neighbour among its eight for which `out` holds.
template <class Out>
bool besideAny(int x, int y, Out out) {
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            if ((dx || dy) && out(x + dx, y + dy))
                return true;
    return false;
}

// The step of an edge cell whose outside is read by `out`, by the rules'
// order (bevel.h).
template <class Out>
int sideStep(int x, int y, Compass light, Out out) {
    bool top = out(x, y - 1), bottom = out(x, y + 1), left = out(x - 1, y), right = out(x + 1, y);
    if (!(top || bottom || left || right)) {
        // only a diagonal: it counts for both sides it touches
        const bool nw = out(x - 1, y - 1), ne = out(x + 1, y - 1), sw = out(x - 1, y + 1), se = out(x + 1, y + 1);
        top = nw || ne;
        bottom = sw || se;
        left = nw || sw;
        right = ne || se;
    }
    const auto [lx, ly] = lightSigns(light);
    if (ly) {
        if (ly < 0 ? top : bottom)
            return 1;
        if (ly < 0 ? bottom : top)
            return -1;
    }
    if (lx) {
        if (lx < 0 ? left : right)
            return 1;
        if (lx < 0 ? right : left)
            return -1;
    }
    return 0;
}

} // namespace

int bevelStep(const Canvas& c, const Ramp& ramp, int x, int y, Compass light, int width, bool ice) {
    if (!full(c, ramp, x, y, ice))
        return 0;
    const auto out = [&](int ox, int oy) { return outside(c, ramp, ox, oy, ice); };
    if (besideAny(x, y, out))
        return sideStep(x, y, light, out);
    if (std::clamp(width, kMinBevelWidth, kMaxBevelWidth) < 2)
        return 0;
    // the second ring: the first counts as outside
    const auto edge = [&](int ox, int oy) {
        return full(c, ramp, ox, oy, ice) && besideAny(ox, oy, out);
    };
    if (besideAny(x, y, edge))
        return sideStep(x, y, light, edge);
    return 0;
}

BevelBrush::BevelBrush(Ramp ramp, Compass light, int width, bool keepLint)
    : ramp_(std::move(ramp)), light_(light), width_(std::clamp(width, kMinBevelWidth, kMaxBevelWidth)),
      keepLint_(keepLint) {}

std::optional<Cell> BevelBrush::paintCell(const Stroke& stroke, int x, int y, double) const {
    const Canvas& c = stroke.canvas();
    const bool ice = stroke.options().ice;
    const int step = bevelStep(c, ramp_, x, y, light_, width_, ice);
    if (!step)
        return std::nullopt;
    const auto out = stepRung(ramp_, c.at(x, y), step, ice);
    // the dark step stops above the ground, so the shape keeps its outline
    if (!out || *out == c.at(x, y) || !inShape(ramp_, *out, ice))
        return std::nullopt;
    return out;
}

void BevelBrush::dab(Stroke& stroke, const Dab& d, int size, double strength) const {
    // Without the guard each image of the dab is stamped on its own by the
    // same light, as the rim light's are: a mirrored copy gets its own bevel
    // whether or not the shape has a twin there.
    if (!keepLint_) {
        Brush::dab(stroke, d, size, strength);
        return;
    }
    const Canvas& c = stroke.canvas();
    const int W = c.width(), H = c.height();
    const Tip tip = stroke.settings().tip;
    using Pos = std::pair<int, int>;
    // The stroke's lint guard, read from its start at the first dab, the
    // canvas a stamp is judged on (the guard's, between stamps), and the
    // cells a stamp would have stepped and the guard refused.
    struct State {
        std::set<std::tuple<int, int, bool, bool, int, double>> done;
        int lastImage = 0;
        std::optional<StrokeLint> guard;
        std::optional<Canvas> next;
        std::set<Pos> refused;
    };
    auto& slot = stroke.brushState();
    if (!slot)
        slot = std::make_shared<State>();
    State& st = *static_cast<State*>(slot.get());
    if (!st.guard) {
        st.guard.emplace(c, ramp_);
        st.next = c;
    }
    // Under a mirror the dab's images are stepped together, each cell with
    // its images, so a symmetric canvas stays symmetric; the stroke's later
    // images of the same dab then add nothing.
    std::vector<Dab> images{d};
    const Symmetry& sym = stroke.options().symmetry;
    const bool mirror =
        sym.mode == SymmetryMode::MirrorX || sym.mode == SymmetryMode::MirrorY || sym.mode == SymmetryMode::MirrorXY;
    if (mirror) {
        if (d.image == 0 && st.lastImage != 0)
            st.done.clear();
        st.lastImage = d.image;
        if (st.done.count({d.x, d.y, d.flipX, d.flipY, size, strength}))
            return;
        images = symmetryDabs(sym, d, W, H);
        for (const Dab& o : images)
            st.done.insert({o.x, o.y, o.flipX, o.flipY, size, strength});
    }
    // The cells the stamp would step, with the way they step, and the ones
    // refused before beside them.
    std::map<Pos, std::pair<Cell, int>> stepped;  // (y, x) -> its cell, its step
    auto consider = [&](int x, int y) {
        if (stepped.count({y, x}))
            return true;
        if (stroke.painted(x, y) || !stroke.paintable(x, y))
            return false;
        const auto out = paintCell(stroke, x, y, strength);
        if (!out)
            return false;
        stepped.emplace(Pos{y, x}, std::pair{*out, bevelStep(c, ramp_, x, y, light_, width_, stroke.options().ice)});
        return true;
    };
    auto orbit = [&](int x, int y) {
        std::vector<Pos> out{{x, y}};
        if (mirror)
            for (const Dab& o : symmetryDabs(sym, Dab{x, y}, W, H))
                if (std::find(out.begin(), out.end(), Pos{o.x, o.y}) == out.end())
                    out.push_back({o.x, o.y});
        return out;
    };
    for (const Dab& o : images)
        for (const auto& [x, y] : footprint(o.x, o.y, size, tip, W, H, o.flipX, o.flipY))
            consider(x, y);
    if (stepped.empty())
        return;
    {
        std::set<Pos> again;  // (x, y)
        for (const auto& [at, out] : stepped)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (dx || dy)
                        if (const Pos p{at.second + dx, at.first + dy}; st.refused.count(p))
                            again.insert(p);
        for (const auto& [x, y] : again) {
            const auto members = orbit(x, y);
            if (!std::all_of(members.begin(), members.end(), [&](const Pos& p) { return consider(p.first, p.second); }))
                for (const Pos& p : members)
                    st.refused.erase(p);
        }
    }
    // Each cell with its images under the mirror: a group steps or stays as
    // one, and only when every image of it steps the same way. Groups in
    // row order, by their first cell.
    std::vector<std::vector<GuardedCell>> groups;
    {
        std::set<Pos> seen;  // (y, x)
        for (const auto& [at, out] : stepped) {
            if (seen.count(at))
                continue;
            std::vector<GuardedCell> group;
            bool whole = true;
            for (const Pos& p : orbit(at.second, at.first)) {
                seen.insert({p.second, p.first});
                const auto it = stepped.find({p.second, p.first});
                if (it != stepped.end() && it->second.second == out.second)
                    group.push_back({p, it->second.first});
                else
                    whole = false;
            }
            if (whole)
                groups.push_back(std::move(group));
            else
                for (const auto& [p, cell] : group)
                    st.refused.erase(p);
        }
    }
    if (groups.empty())
        return;
    // The lit groups are judged first, then the dark ones on what they
    // left: where the two would make a ladder of the face between them (a
    // face more than three cells across, read as a gradient with its
    // middle rung too wide), the lit edge stays and the dark one gives way.
    std::vector<char> on(groups.size(), 1);
    for (const int sign : {1, -1}) {
        std::vector<std::vector<GuardedCell>> part;
        std::vector<size_t> at;
        for (size_t g = 0; g < groups.size(); ++g) {
            const auto& [p, out] = groups[g].front();
            if (stepped.at({p.second, p.first}).second == sign) {
                part.push_back(groups[g]);
                at.push_back(g);
            }
        }
        if (part.empty())
            continue;
        const std::vector<char> kept = keepGroups(*st.guard, *st.next, part);
        for (size_t i = 0; i < at.size(); ++i)
            on[at[i]] = kept[i];
    }
    for (size_t g = 0; g < groups.size(); ++g)
        for (const auto& [p, out] : groups[g]) {
            if (on[g]) {
                stroke.set(p.first, p.second, out, strength);
                st.refused.erase(p);
            } else {
                st.refused.insert(p);
            }
        }
}

} // namespace bw
