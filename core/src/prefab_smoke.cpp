// The smoke smart prefab (prefab.h): a plume rising from the layer's bottom,
// leaning with `drift`, widening and thinning as it climbs. Integer maths
// throughout, the randomness a hash of the seed: the same cells on every
// platform.

#include "prefab_kit.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace bw::prefab::detail {

namespace {

// The whole square root of n (n >= 0), rounded down.
std::int64_t isqrt(std::int64_t n) {
    std::int64_t r = 0;
    for (std::int64_t bit = std::int64_t(1) << 30; bit > 0; bit >>= 1)
        if ((r + bit) * (r + bit) <= n)
            r += bit;
    return r;
}

} // namespace

// smoke: row t up from the bottom of a plume `height` rows tall is a tent of
// rungs on the ramp: its peak three cells across at the plume's centre, a
// rung less each cell out, down to the ramp's first shade over black (░ over
// black), which runs on to the plume's edge as haze. So every shade but the
// haze is one cell wide across a row, and the peak three. The peak falls
// from the ramp's seventh rung (▓ of its third colour over its second) at
// the bottom to its first at the top, so the smoke thins as it rises; the
// width grows a little at a time, and the top third rounds off. The centre
// leans `drift` percent of a column a row and wanders a column or two by
// the seed, as do the edges. The rungs are then kept one apart down the
// columns too, so the gradient never skips a rung.
Canvas smoke(const Input& in) {
    const Ramp ramp = rampParam(in, "ramp");
    const int drift = intParam(in, "drift");
    const std::uint64_t seed = mix64(std::uint64_t(std::int64_t(intParam(in, "seed"))));
    const int rows = std::min(intParam(in, "height"), in.height);
    const int w = in.width, h = in.height;
    const int peak = std::min(ramp.topRung(), 2 * kRungsPerStep - 1);

    std::vector<int> rung(std::size_t(w) * std::size_t(h), 0);
    const int round = rows - rows / 3;  // the first row of the rounded top
    int centre = 0;
    for (int t = 0; t < rows; ++t) {
        const int y = h - 1 - t;
        const int cap = rows == 1 ? 1 : 1 + (peak - 1) * (rows - 1 - t) / (rows - 1);
        // at most a column from the row below's, and the bottom two rows'
        // the same: a plateau then has a cell under or over it as light,
        // so its cells aren't lighter than all of their neighbours
        const int tc = std::max(t, 1);
        const int aim = w / 2 + drift * tc / 100 + valueNoise(seed, 1, tc, 4, 2 + tc / 6) - (2 + tc / 6) / 2;
        centre = t == 0 ? aim : std::clamp(aim, centre - 1, centre + 1);
        int half = 2 + t * 2 / 3 + valueNoise(seed, 2, t, 3, 1 + t / 5);
        if (t >= round) {
            // a quarter ellipse over the top third
            const std::int64_t d = rows - round + 1, e = t - round + 1;
            half = int(isqrt(std::int64_t(half) * half * (d * d - e * e) / (d * d)));
        }
        half = std::max(half, cap);
        for (int dx = -half; dx <= half; ++dx) {
            const int x = centre + dx;
            if (x < 0 || x >= w)
                continue;
            const int adx = dx < 0 ? -dx : dx;
            rung[std::size_t(y) * std::size_t(w) + std::size_t(x)] = std::clamp(cap + 1 - adx, 1, cap);
        }
    }
    oneRungApart(rung, w, h);
    // a plume leaning hard still shears a plateau to one cell
    lowerLonePeaks(rung, w, h, 1);
    // and where the centre steps on a different row from the one the cap
    // falls on, a flank can jog a column for a single row, leaving one cell
    // of another rung between two of the same down a column, which reads as a
    // break in that line (the lint's gap: a line of one rung two cells either
    // side, one cell thick, and what is beside it on one side the same as the
    // break): it takes their rung. Other lone cells are left as they are.
    auto at = [&](int x, int y) { return rung[std::size_t(y) * std::size_t(w) + std::size_t(x)]; };
    for (int pass = 0; pass < 16; ++pass) {
        bool changed = false;
        for (int y = 2; y + 2 < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int r = at(x, y), l = at(x, y - 1);
                if (r <= 0 || l <= 0 || r == l || at(x, y + 1) != l || at(x, y - 2) != l || at(x, y + 2) != l)
                    continue;
                bool thin = true, beside = false;
                for (const int dx : {-1, 1}) {
                    if (x + dx < 0 || x + dx >= w) {
                        thin = false;  // off the canvas is not something else
                        break;
                    }
                    thin = thin && at(x + dx, y - 1) != l && at(x + dx, y + 1) != l;
                    beside = beside || (at(x + dx, y - 1) == r && at(x + dx, y) == r && at(x + dx, y + 1) == r);
                }
                if (thin && beside) {
                    rung[std::size_t(y) * std::size_t(w) + std::size_t(x)] = l;
                    changed = true;
                }
            }
        if (changed) {
            oneRungApart(rung, w, h);
            lowerLonePeaks(rung, w, h, 1);
        }
        // a fill can widen a rung, and narrowing one can open another break
        const std::vector<int> before = rung;
        narrowWideRungs(rung, w, h, 1);
        if (!changed && rung == before)
            break;
    }

    Canvas cv(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int r = rung[std::size_t(y) * std::size_t(w) + std::size_t(x)];
            cv.at(x, y) = r > 0 ? rungCellFor(ramp, r, in.ice) : blank();
        }
    return cv;
}

} // namespace bw::prefab::detail
