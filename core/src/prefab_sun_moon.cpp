// The sun-moon smart prefab (prefab.h): a disc in half-block pixels with a
// glow of rings around it. Integer maths throughout: the same cells on every
// platform.

#include "prefab_kit.h"

#include "blockwright/halfblock.h"
#include "blockwright/palette.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace bw::prefab::detail {

namespace {

// Whether a pixel of the disc at (dx, dy) from its centre, in half-pixel
// units with `rr` the squared radius in those units, is lit when `percent`
// of the disc is: lit from the right, the shadow's edge the ellipse at
// x = w (1 - 2 percent / 100), w the disc's half-width on that row, so the
// lit share of the area is percent / 100.
bool lit(std::int64_t dx, std::int64_t dy, std::int64_t rr, int percent) {
    const std::int64_t w2 = rr - dy * dy;  // the half-width squared
    const std::int64_t a = 100 - 2 * std::int64_t(percent);
    const std::int64_t l = 100 * dx;
    // l > a * sqrt(w2), without the root
    if (a >= 0)
        return l > 0 && l * l > a * a * w2;
    if (l >= 0)
        return w2 > 0 || l > 0;
    return l * l < a * a * w2;
}

} // namespace

// sun-moon: the disc is the glow ramp's lightest colour, `radius` columns
// (pixels) across from its centre at column `x`, row `y`. A moon is lit
// `phase` percent, from the right; its unlit part is left on the key colour.
// Around it `halo` rings, each a row deep and two columns wide, climb down
// the ramp a rung each from the one below the disc's colour, the first
// three the shades over the next colour, until the ramp's black.
Canvas sunMoon(const Input& in) {
    const std::string& body = textParam(in, "body");
    if (body != "sun" && body != "moon")
        fail("parameter \"body\" is \"" + body + "\", not sun or moon");
    const Ramp ramp = rampParam(in, "glow");
    const int radius = intParam(in, "radius");
    const int phase = body == "sun" ? 100 : intParam(in, "phase");
    const int halo = intParam(in, "halo");
    const int cx = intParam(in, "x"), cy = intParam(in, "y");
    const int top = ramp.topRung();
    const std::uint8_t light = ramp.colours.back();

    // Half-pixel units: a pixel is a column wide and half a row deep, so a
    // column is 2 units and a row 4; the disc's centre is the middle of
    // its cell.
    const std::int64_t rr = 4 * std::int64_t(radius) * radius;
    const auto inDisc = [&](std::int64_t dx, std::int64_t dy) { return dx * dx + dy * dy <= rr; };

    const auto cellInDisc = [&](int x, int r) {
        const std::int64_t dx = 2 * (std::int64_t(x) - cx), dy = 4 * (std::int64_t(r) - cy);
        return inDisc(dx, dy - 1) || inDisc(dx, dy + 1);
    };

    // Each cell's distance from the disc's cells in tenths of a unit, a
    // column 2 units and a row 4 (a pixel is a column wide and half a row
    // deep): two passes of a 5x5 chamfer distance, whole numbers only and
    // within a few percent of the straight line.
    constexpr int kFar = 1 << 28;
    struct Step { int dx, dr, cost; };
    static constexpr Step kSteps[] = {{-1, 0, 20}, {-2, -1, 57}, {-1, -1, 45}, {0, -1, 40},
                                      {1, -1, 45},  {2, -1, 57},  {-1, -2, 82}, {1, -2, 82}};
    // The grid reaches past the layer by the glow's reach (a ring is a row
    // deep and two columns wide), so a disc off the layer still glows into it.
    const int padR = halo + 1, padC = 2 * halo + 2;
    const int gw = in.width + 2 * padC, gh = in.height + 2 * padR;
    const auto at = [&](int x, int r) { return std::size_t(r + padR) * std::size_t(gw) + std::size_t(x + padC); };
    std::vector<int> dist(std::size_t(gw) * std::size_t(gh), kFar);
    for (int r = -padR; r < in.height + padR; ++r)
        for (int x = -padC; x < in.width + padC; ++x)
            if (cellInDisc(x, r))
                dist[at(x, r)] = 0;
    const auto relax = [&](int x, int r, int nx, int nr, int cost) {
        if (nx >= -padC && nr >= -padR && nx < in.width + padC && nr < in.height + padR)
            dist[at(x, r)] = std::min(dist[at(x, r)], dist[at(nx, nr)] + cost);
    };
    for (int r = -padR; r < in.height + padR; ++r)
        for (int x = -padC; x < in.width + padC; ++x)
            for (const Step& s : kSteps)
                relax(x, r, x + s.dx, r + s.dr, s.cost);
    for (int r = in.height + padR - 1; r >= -padR; --r)
        for (int x = in.width + padC - 1; x >= -padC; --x)
            for (const Step& s : kSteps)
                relax(x, r, x - s.dx, r - s.dr, s.cost);

    // The rings: a row deep and two columns wide, the first right beside
    // the disc, so the glow climbs to it a rung a cell.
    Pixels px(in.width, in.height);
    Canvas cv(in.width, in.height);
    const bool glows = halo > 0 && top - 1 >= 1;
    for (int r = 0; r < in.height; ++r)
        for (int x = 0; x < in.width; ++x) {
            const std::int64_t dx = 2 * (std::int64_t(x) - cx);
            // the pixels' centres below the disc's centre
            const std::int64_t dyTop = 4 * (std::int64_t(r) - cy) - 1, dyBottom = dyTop + 2;
            if (dist[at(x, r)] == 0) {
                // A pixel beside the disc takes the glow's lightest shade only
                // next to a lit disc pixel; the unlit side stays blank.
                const auto colour = [&](std::int64_t dy, std::int64_t other) {
                    if (inDisc(dx, dy))
                        return lit(dx, dy, rr, phase) ? int(light) : -1;
                    return glows && inDisc(dx, other) && lit(dx, other, rr, phase) ? int(light) : -1;
                };
                px.set(x, 2 * r, colour(dyTop, dyBottom));
                px.set(x, 2 * r + 1, colour(dyBottom, dyTop));
                continue;
            }
            const int ring = (dist[at(x, r)] - 10) / 40;
            if (ring < halo && top - 1 - ring >= 1)
                cv.at(x, r) = rungCellFor(ramp, top - 1 - ring, in.ice);
            else
                cv.at(x, r) = blank();
        }
    // No lit cell of the disc without a lit cell above, below or beside
    // it: a thin crescent's tips would be specks. Taken off until none is
    // left, so a thinner crescent never keeps a cell a wider one loses. A
    // whole disc keeps every cell, so a disc a cell across still shows.
    const auto litCell = [&](int x, int r) {
        return x >= 0 && r >= 0 && x < in.width && r < in.height && dist[at(x, r)] == 0 &&
               ((px.at(x, 2 * r) >= 0 && inDisc(2 * (std::int64_t(x) - cx), 4 * (std::int64_t(r) - cy) - 1)) ||
                (px.at(x, 2 * r + 1) >= 0 && inDisc(2 * (std::int64_t(x) - cx), 4 * (std::int64_t(r) - cy) + 1)));
    };
    for (bool changed = phase < 100; changed;) {
        changed = false;
        for (int r = 0; r < in.height; ++r)
            for (int x = 0; x < in.width; ++x)
                if (litCell(x, r) && !litCell(x - 1, r) && !litCell(x + 1, r) && !litCell(x, r - 1) &&
                    !litCell(x, r + 1)) {
                    for (const int py : {2 * r, 2 * r + 1})
                        px.set(x, py, -1);  // the outside half is lit only for its partner
                    changed = true;
                }
    }

    // the disc's cells over the glow
    const Canvas disc = px.cells(in.ice);
    for (int r = 0; r < in.height; ++r)
        for (int x = 0; x < in.width; ++x)
            if (px.at(x, 2 * r) >= 0 || px.at(x, 2 * r + 1) >= 0)
                cv.at(x, r) = disc.at(x, r);
            else if (dist[at(x, r)] == 0)
                cv.at(x, r) = blank();  // the moon's unlit part
    return cv;
}

} // namespace bw::prefab::detail
