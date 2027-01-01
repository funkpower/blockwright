#include "blockwright/brushes/glow.h"

#include "blockwright/ansi.h"
#include "blockwright/brushes/detail.h"
#include "blockwright/brushes/guard.h"
#include "blockwright/brushes/shading.h"
#include "blockwright/palette.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <vector>

namespace bw {

namespace {

// A cell's rung on the ramp, read as it shows with `ice`.
std::optional<int> rungShown(const Ramp& ramp, const Cell& cell, bool ice) {
    return rungOf(ramp, iceCell(cell, ice));
}

// The lowest rung that is a source.
int sourceFloor(const Ramp& ramp, int sourceRungs) {
    return ramp.topRung() - (std::clamp(sourceRungs, kMinGlowSource, kMaxGlowSource) - 1);
}

bool isSource(const Canvas& c, const Ramp& ramp, int x, int y, int floor, bool ice) {
    if (!c.contains(x, y))
        return false;
    const auto r = rungShown(ramp, c.at(x, y), ice);
    return r && *r >= floor && ramp.topRung() > 0;
}

// Perceived brightness of a palette colour, as composite.cpp and
// text_style.cpp rank them.
int luma(std::uint8_t i) {
    const Rgb& c = kPalette[i & 15];
    return 299 * c.r + 587 * c.g + 114 * c.b;
}

// How bright a cell on some ramp shows (`shown` is already as it shows, through
// iceCell): its flat colour, or its shade's foreground and background mixed by
// the quarters the glyph covers, in quarters of luma. Empty for anything else.
std::optional<int> shownLuma(const Cell& shown) {
    if (const auto c = solidColour(shown))
        return 4 * luma(*c);
    if (!shown.fg.isIndexed() || !shown.bg.isIndexed())
        return std::nullopt;
    int q = 0;
    switch (shown.ch.codePointOr(kNoCodePoint)) {
    case kShadeLight: q = 1; break;
    case kShadeMedium: q = 2; break;
    case kShadeDark: q = 3; break;
    default: return std::nullopt;
    }
    return q * luma(shown.fg.paletteIndex()) + (4 - q) * luma(shown.bg.paletteIndex());
}

// Whether `out`, the cell the glow writes at rung `rung` of `ramp`, may
// replace `cell`, which is on another named ramp (another glow's hue): it has
// to show brighter than the cell does, and stand more than a rung above the
// cell's rung on each other ramp the cell is on, both measured as a share of
// the ramp's top rung (`rung` / top), since the ramps differ in length. So
// where two glows meet the stronger wins, within a rung the first stays, and
// the cell never darkens. False when the cell is on no other named ramp.
bool outshines(const Ramp& ramp, int rung, const Cell& out, const Cell& cell, bool ice) {
    bool onOther = false;
    for (const Ramp& r : namedRamps()) {
        if (r.colours == ramp.colours)
            continue;
        if (const auto k = rungShown(r, cell, ice)) {
            onOther = true;
            if (std::int64_t(rung) * r.topRung() <= std::int64_t(*k + 1) * ramp.topRung())
                return false;
        }
    }
    if (!onOther)
        return false;
    const auto was = shownLuma(iceCell(cell, ice)), now = shownLuma(iceCell(out, ice));
    return was && now && *now > *was;
}

} // namespace

std::optional<int> glowRung(const Canvas& c, const Ramp& ramp, int x, int y, int reach, int sourceRungs, bool ice) {
    const int R = std::clamp(reach, kMinGlowReach, kMaxGlowReach);
    const int floor = sourceFloor(ramp, sourceRungs);
    int best = 0;
    for (int dy = -(R / 2); dy <= R / 2; ++dy)
        for (int dx = -R; dx <= R; ++dx) {
            if ((!dx && !dy) || dx * dx + 4 * dy * dy > R * R)
                continue;
            const int sx = x + dx, sy = y + dy;
            if (!isSource(c, ramp, sx, sy, floor, ice))
                continue;
            const int level = std::max(std::abs(dx), std::abs(dy));
            best = std::max(best, *rungShown(ramp, c.at(sx, sy), ice) - level);
        }
    if (best <= 0)
        return std::nullopt;
    return best;
}

GlowBrush::GlowBrush(Ramp ramp, int reach, int sourceRungs, bool keepLint)
    : ramp_(std::move(ramp)), reach_(std::clamp(reach, kMinGlowReach, kMaxGlowReach)),
      source_(std::clamp(sourceRungs, kMinGlowSource, kMaxGlowSource)), keepLint_(keepLint) {}

std::optional<Cell> GlowBrush::paintCell(const Stroke& stroke, int x, int y, double) const {
    const Canvas& c = stroke.canvas();
    const bool ice = stroke.options().ice;
    if (!c.contains(x, y) || isSource(c, ramp_, x, y, sourceFloor(ramp_, source_), ice))
        return std::nullopt;
    const auto glow = glowRung(c, ramp_, x, y, reach_, source_, ice);
    if (!glow)
        return std::nullopt;
    const Cell& cell = c.at(x, y);
    std::optional<Cell> out;
    if (const auto cur = rungShown(ramp_, cell, ice)) {
        if (*cur >= *glow)
            return std::nullopt;
        out = stepRung(ramp_, cell, *glow - *cur, ice);
    } else {
        // another glow's hue: judged on the cell the glow writes, after iCE
        // off has stopped it short of a bright background, with the cell's
        // underline, bold and italic kept as the climb on the ramp keeps them
        Cell ground = rungCell(ramp_, 0);
        ground.attrs |= cell.attrs & attr::Formatting;
        out = stepRung(ramp_, ground, *glow, ice);
        if (out) {
            const auto rung = rungShown(ramp_, *out, ice);
            if (!rung || !outshines(ramp_, *rung, *out, cell, ice))
                return std::nullopt;
        }
    }
    if (!out || *out == cell)
        return std::nullopt;
    return out;
}

void GlowBrush::dab(Stroke& stroke, const Dab& d, int size, double strength) const {
    // Without the guard each image of the dab is stamped on its own, as the
    // bevel's are: a mirrored copy glows from the sources beside it.
    if (!keepLint_) {
        Brush::dab(stroke, d, size, strength);
        return;
    }
    const Canvas& c = stroke.canvas();
    const int W = c.width(), H = c.height();
    const Tip tip = stroke.settings().tip;
    const bool ice = stroke.options().ice;
    using Pos = std::pair<int, int>;
    // The stroke's lint guard, read from its start at the first dab, the
    // canvas a stamp is judged on (the guard's, between stamps), and the
    // cells a stamp would have lit and the guard refused.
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
    std::map<Pos, std::pair<Cell, int>> lit;  // (y, x) -> its cell, its glow rung
    auto consider = [&](int x, int y) {
        if (lit.count({y, x}))
            return true;
        if (stroke.painted(x, y) || !stroke.paintable(x, y))
            return false;
        const auto out = paintCell(stroke, x, y, strength);
        if (!out)
            return false;
        lit.emplace(Pos{y, x}, std::pair{*out, *glowRung(c, ramp_, x, y, reach_, source_, ice)});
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
    if (lit.empty())
        return;
    {
        std::set<Pos> again;  // (x, y)
        for (const auto& [at, out] : lit)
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
    // Each cell with its images under the mirror: a group lights or stays as
    // one, and only when every image of it takes the same cell.
    std::vector<std::pair<int, std::vector<GuardedCell>>> ranked;  // glow rung, group
    {
        std::set<Pos> seen;  // (y, x)
        for (const auto& [at, out] : lit) {
            if (seen.count(at))
                continue;
            std::vector<GuardedCell> group;
            bool whole = true;
            for (const Pos& p : orbit(at.second, at.first)) {
                seen.insert({p.second, p.first});
                const auto it = lit.find({p.second, p.first});
                if (it != lit.end() && it->second.first == out.first)
                    group.push_back({p, it->second.first});
                else
                    whole = false;
            }
            if (whole)
                ranked.push_back({out.second, std::move(group)});
            else
                for (const auto& [p, cell] : group)
                    st.refused.erase(p);
        }
    }
    if (ranked.empty())
        return;
    // The brightest rungs are judged first, so the ladder is kept from the
    // source out and a refused cell cuts it off rather than leaving a gap.
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<std::vector<GuardedCell>> groups;
    groups.reserve(ranked.size());
    for (auto& [rung, group] : ranked)
        groups.push_back(std::move(group));
    const std::vector<char> kept = keepGroups(*st.guard, *st.next, groups);
    for (size_t g = 0; g < groups.size(); ++g)
        for (const auto& [p, out] : groups[g]) {
            if (kept[g]) {
                stroke.set(p.first, p.second, out, strength);
                st.refused.erase(p);
            } else {
                st.refused.insert(p);
            }
        }
}

} // namespace bw
