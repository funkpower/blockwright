// The fire smart prefab (prefab.h): flames standing on the layer's bottom,
// red at their edges and hottest at their core. Integer maths throughout,
// the randomness a hash of the seed: the same cells on every platform.

#include "prefab_kit.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace bw::prefab::detail {

// fire: `width` columns of flame centred on the layer's bottom row, each
// column as tall as a parabola over the width (`height` rows at the middle)
// cut by tongues: value noise by the seed takes up to two fifths off a
// column, and no column is left alone above or below both its neighbours,
// so a tongue is two columns wide at the least. Each cell's rung is its
// first colour above black at the flame's edge and one more each cell in
// (the city-block distance to the nearest cell outside the flame, the
// layer's bottom not an edge), up to the ramp's top: the core, low and in
// the middle, is the hottest.
// A `width` past the layer's is the layer's: the flame fills the layer from
// edge to edge, its arch and tongues drawn across that width, not a wider
// flame cut off at the layer's sides (whose cut leaves wide rungs, and the
// steps that narrow them open breaks, that nothing after can close).
Canvas fire(const Input& in) {
    const Ramp ramp = rampParam(in, "ramp");
    const std::uint64_t seed = mix64(std::uint64_t(std::int64_t(intParam(in, "seed"))));
    const int rows = std::min(intParam(in, "height"), in.height);
    const int w = in.width, h = in.height;
    const int width = std::min(intParam(in, "width"), w);
    const int left = (w - width) / 2;

    std::vector<int> tall(std::size_t(width), 0);
    const std::int64_t span = std::int64_t(width) * width;
    for (int i = 0; i < width; ++i) {
        const std::int64_t u = 2 * std::int64_t(i) + 1 - width;  // half columns from the middle
        const std::int64_t arch = std::int64_t(rows) * (span - u * u) / span;
        const int cut = valueNoise(seed, 6, i, 3, 40);
        tall[std::size_t(i)] = std::max(1, int(arch * (100 - cut) / 100));
    }
    noLoneSpikes(tall);

    // The distance in, on a grid a cell wider on each side and taller at
    // the top than the layer, so the flame's edge there is an edge too.
    const int gw = w + 2, gh = h + 1;
    constexpr int kFar = 1 << 20;
    std::vector<int> d(std::size_t(gw) * std::size_t(gh), 0);
    for (int i = 0; i < width; ++i) {
        const int x = left + i;
        if (x < 0 || x >= w)
            continue;
        for (int t = 0; t < tall[std::size_t(i)]; ++t)
            d[std::size_t(h - t) * std::size_t(gw) + std::size_t(x + 1)] = kFar;
    }
    oneRungApart(d, gw, gh);
    lowerLonePeaks(d, gw, gh, 1);
    narrowWideRungs(d, gw, gh, 1);

    // The hottest rung the flame reaches is never the first shade of a step
    // alone (░ with no ▒ or ▓ beside it): a ramp sharing that step's two
    // colours would see that one glyph only. It comes down to the colour
    // below, as solid.
    const int edge = kRungsPerStep;  // the ramp's first colour above black
    const int most = *std::max_element(d.begin(), d.end());
    if (most > 1 && edge - 1 + most < ramp.topRung() && (edge - 1 + most) % kRungsPerStep == 1)
        for (int& n : d)
            n = std::min(n, most - 1);
    Canvas cv(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int n = d[std::size_t(y + 1) * std::size_t(gw) + std::size_t(x + 1)];
            cv.at(x, y) = n > 0 ? rungCellFor(ramp, std::min(ramp.topRung(), edge - 1 + n), in.ice) : blank();
        }
    return cv;
}

} // namespace bw::prefab::detail
