// The land smart prefabs (prefab.h): mountains, a tree line, ground and
// water. Integer maths throughout, the randomness splitmix64 (mix64) of the
// seed and a place: the same cells on every platform.

#include "prefab_kit.h"

#include "blockwright/halfblock.h"
#include "blockwright/palette.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace bw::prefab::detail {

namespace {

std::uint64_t seedOf(const Input& in) { return mix64(std::uint64_t(std::int64_t(intParam(in, "seed")))); }

// A hash of the seed, a stream (what the number is for) and a place.
std::uint64_t hashAt(std::uint64_t seed, std::uint64_t stream, std::int64_t a, std::int64_t b = 0) {
    return mix64(seed ^ mix64(stream << 48 ^ std::uint64_t(a) << 24 ^ std::uint64_t(b)));
}

// ---- mountains --------------------------------------------------------------

// The ridge's height in pixels at each column, from `lo` to `hi`: octaves of
// value noise folded at zero, so the octaves make peaks and not hills, each
// half the period of the one before and `persistence` percent of its
// amplitude, scaled so the lowest column is `lo` and the highest `hi`.
std::vector<int> ridge(int width, int lo, int hi, int persistence, std::uint64_t seed) {
    std::vector<std::int64_t> sum(static_cast<std::size_t>(width), 0);
    std::int64_t amplitude = 1 << 20;
    int octave = 0;
    for (int period = 32; period >= 4; period /= 2, ++octave) {
        const auto value = [&](std::int64_t i) {
            return std::int64_t(hashAt(seed, 1, octave, i) % std::uint64_t(2 * amplitude + 1)) - amplitude;
        };
        for (int x = 0; x < width; ++x) {
            const std::int64_t i = x / period, t = x % period;
            const std::int64_t a = value(i), b = value(i + 1);
            const std::int64_t v = a + (b - a) * t / period;
            // folded, so the octave's zeros are sharp peaks
            sum[std::size_t(x)] += amplitude - 2 * (v < 0 ? -v : v);
        }
        amplitude = amplitude * persistence / 100;
    }
    const auto [mn, mx] = std::minmax_element(sum.begin(), sum.end());
    const std::int64_t low = *mn, span = std::max<std::int64_t>(1, *mx - *mn);
    std::vector<int> out(static_cast<std::size_t>(width));
    for (int x = 0; x < width; ++x)
        out[std::size_t(x)] = lo + int((sum[std::size_t(x)] - low) * (hi - lo) / span);
    // No column alone above or below both its neighbours: on the ridge's
    // edge cells that reads as a break in a line. Clamped until none is
    // left, a pass at a time.
    for (bool changed = true; changed;) {
        changed = false;
        for (int x = 1; x + 1 < width; ++x) {
            const int a = out[std::size_t(x - 1)], b = out[std::size_t(x + 1)];
            const int v = std::clamp(out[std::size_t(x)], std::min(a, b), std::max(a, b));
            changed = changed || v != out[std::size_t(x)];
            out[std::size_t(x)] = v;
        }
    }
    return out;
}

} // namespace

// mountains: a ridge across the layer's bottom `height` rows, its highest
// peak at that height and its lowest a third of it, filled solid down to the
// bottom: the faces rising to the right (towards the light, at the left) in
// the ramp's second-lightest colour, the ones falling in the colour below.
Canvas mountains(const Input& in) {
    const Ramp ramp = rampParam(in, "ramp");
    const int n = int(ramp.colours.size());
    const int lit = ramp.colours[std::size_t(std::max(1, n - 2))];
    const int shade = ramp.colours[std::size_t(std::max(1, n - 3))];
    const int rows = std::min(intParam(in, "height"), in.height);
    const int hi = 2 * rows, lo = std::max(1, hi / 3);
    const std::vector<int> h = ridge(in.width, lo, hi, 25 + intParam(in, "roughness") / 2, seedOf(in));

    // The faces: a zigzag over the ridge, a face turning only where the
    // ridge has turned back by `turn` pixels, so a small bump on a face
    // doesn't split it.
    const int turn = std::max(2, (hi - lo) / 8);
    std::vector<char> facesLight(std::size_t(in.width), 1);
    const auto paint = [&](int from, int to, bool light) {
        for (int x = from; x < to; ++x)
            facesLight[std::size_t(x)] = light;
    };
    int dir = 1, from = 0, ext = h[0], extX = 0;
    for (int x = 1; x < in.width; ++x) {
        const int v = h[std::size_t(x)];
        if (dir > 0 ? v >= ext : v <= ext) {
            ext = v;
            extX = x;
        } else if (dir > 0 ? ext - v >= turn : v - ext >= turn) {
            paint(from, extX + 1, dir > 0);
            from = extX + 1;
            dir = -dir;
            ext = v;
            extX = x;
        }
    }
    paint(from, in.width, dir > 0);

    Pixels px(in.width, in.height);
    for (int x = 0; x < in.width; ++x)
        for (int py = px.h - h[std::size_t(x)]; py < px.h; ++py)
            px.set(x, py, facesLight[std::size_t(x)] ? lit : shade);
    return px.cells(in.ice);
}

// ---- tree line --------------------------------------------------------------

namespace {

struct Depth {
    int minHeight, maxHeight;  // pixels
    int minWidth, maxWidth;    // columns
    int spacing;               // percent of a tree's width to the next
    int trunk;                 // trunk pixels below the crown, even
    int trunkWidth;
    bool lit;                  // a lit side in light green
};

Depth depthOf(const std::string& depth) {
    if (depth == "far")
        return {4, 6, 3, 5, 60, 0, 0, false};
    if (depth == "mid")
        return {8, 12, 5, 7, 75, 2, 1, true};
    if (depth == "near")
        return {14, 22, 8, 12, 85, 4, 2, true};
    fail("parameter \"depth\" is \"" + depth + "\", not far, mid or near");
}

// Whether the pixel (x, y) is inside the ellipse with centre (cx2 / 2,
// cy2 / 2) and radii rx2 / 2, ry2 / 2: everything doubled, so a pixel's
// centre is a whole number.
bool inEllipse(int x, int y, std::int64_t cx2, std::int64_t cy2, std::int64_t rx2, std::int64_t ry2) {
    if (rx2 <= 0 || ry2 <= 0)
        return false;
    const std::int64_t dx = 2 * std::int64_t(x) + 1 - cx2, dy = 2 * std::int64_t(y) + 1 - cy2;
    return dx * dx * ry2 * ry2 + dy * dy * rx2 * rx2 <= rx2 * rx2 * ry2 * ry2;
}

// A pine: a triangle from its apex down to its trunk, the left half lit.
void pine(Pixels& px, int left, int w, int top, int crownRows, const Depth& d, int body, int light) {
    const int centre = left + w / 2;
    for (int i = 0; i < crownRows; ++i) {
        const int half = (i + 1) * (w / 2) / crownRows;
        for (int x = centre - half; x <= centre + half; ++x)
            px.set(x, top + i, d.lit && x < centre && i > 0 ? light : body);
    }
}

// A round tree: an ellipse of a crown, lit at the top left.
void roundTree(Pixels& px, int left, int w, int top, int crownRows, const Depth& d, int body, int light) {
    const std::int64_t cx2 = 2 * std::int64_t(left) + w, cy2 = 2 * std::int64_t(top) + crownRows;
    const std::int64_t rx2 = w, ry2 = crownRows;
    for (int y = top; y < top + crownRows; ++y)
        for (int x = left; x < left + w; ++x) {
            if (!inEllipse(x, y, cx2, cy2, rx2, ry2))
                continue;
            const bool lit = d.lit && inEllipse(x, y, cx2 - rx2 / 3, cy2 - ry2 / 3, rx2 * 2 / 3, ry2 * 2 / 3);
            px.set(x, y, lit ? light : body);
        }
}

} // namespace

// tree-line: one row of trees standing on the layer's bottom, pines and
// round trees by turns of the seed. `depth` far draws small dim trees close
// together, mid larger ones with a lit side and a trunk, near the largest;
// `density` is the percent of places that hold a tree.
Canvas treeLine(const Input& in) {
    const Depth d = depthOf(textParam(in, "depth"));
    const int density = intParam(in, "density");
    const std::uint64_t seed = seedOf(in);
    Pixels px(in.width, in.height);
    const int bottom = px.h;  // the pixel row below the layer
    std::int64_t i = 0;
    for (int left = -int(hashAt(seed, 2, -1) % std::uint64_t(d.minWidth)); left < in.width; ++i) {
        const std::uint64_t h = hashAt(seed, 3, i);
        const int w = d.minWidth + int(h % std::uint64_t(d.maxWidth - d.minWidth + 1));
        const int tall = std::min(bottom, d.minHeight + int((h >> 8) % std::uint64_t(d.maxHeight - d.minHeight + 1)));
        const bool present = int((h >> 16) % 100) < density;
        const bool round = (h >> 24) % 3 == 0;
        // an even trunk, so the crowns end on a cell's edge: a row of
        // crowns' last pixels over the dark would need a half block in
        // every cell of it, too many bytes for one IRC line
        const int trunk = std::min(d.trunk, tall / 3) / 2 * 2;
        const int crown = tall - trunk, top = bottom - tall;
        if (present) {
            const int centre = left + w / 2;
            for (int y = bottom - trunk; y < bottom; ++y)
                for (int x = centre - d.trunkWidth / 2; x < centre - d.trunkWidth / 2 + d.trunkWidth; ++x)
                    px.set(x, y, Brown);
            if (round)
                roundTree(px, left, w, top, crown, d, Green, LightGreen);
            else
                pine(px, left, w, top, crown, d, Green, LightGreen);
        }
        left += std::max(1, w * d.spacing / 100 + int((h >> 32) % 2));
    }
    // No hole one pixel wide between two trees nor dark notch one pixel
    // wide where one's light meets another's, and no one column standing
    // above or sunk below a flat top two columns wide on each side: all
    // read as a break in a line.
    for (int y = 0; y < px.h; ++y)
        for (int x = 1; x + 1 < px.w; ++x)
            if (const int c = px.at(x - 1, y); c >= 0 && px.at(x + 1, y) == c && (px.at(x, y) < 0 || c == LightGreen))
                px.set(x, y, c);
    std::vector<int> topOf(std::size_t(px.w), px.h);
    for (int x = 0; x < px.w; ++x)
        for (int y = 0; y < px.h; ++y)
            if (px.at(x, y) >= 0) {
                topOf[std::size_t(x)] = y;
                break;
            }
    for (int x = 2; x + 2 < px.w; ++x) {
        const int t = topOf[std::size_t(x - 1)];
        if (topOf[std::size_t(x)] == t || topOf[std::size_t(x - 2)] != t || topOf[std::size_t(x + 1)] != t ||
            topOf[std::size_t(x + 2)] != t)
            continue;
        for (int y = std::min(t, topOf[std::size_t(x)]); y < std::max(t, topOf[std::size_t(x)]); ++y)
            px.set(x, y, y < t ? -1 : px.at(x - 1, y));
        topOf[std::size_t(x)] = t;
    }
    return px.cells(in.ice);
}

// ---- ground and water -------------------------------------------------------

namespace {

// The bands of a ground or water layer: from the ramp's second-lightest
// colour at the top row (the horizon) down to its first colour above black
// at the bottom, every row a ramp cell, so the layer covers all its cells.
// Without iCE the lightest band is the darker of the ramp's first two
// bright neighbours, when it has any below the second-lightest.
std::vector<Cell> bands(const Ramp& ramp, int rows, bool ice) {
    const int n = int(ramp.colours.size());
    int top = std::max(1, n - 2);
    // without iCE no shade between two bright colours (it would need a
    // bright background): the bands stop at the first bright pair's darker
    if (!ice)
        for (int i = 1; i + 1 <= top; ++i)
            if (ramp.colours[std::size_t(i)] >= 8 && ramp.colours[std::size_t(i + 1)] >= 8) {
                top = i;
                break;
            }
    const int hi = kRungsPerStep * top, lo = kRungsPerStep;
    std::vector<int> rungs = bandRungs(rows, lo, hi);
    std::reverse(rungs.begin(), rungs.end());
    std::vector<Cell> out;
    for (int r : rungs)
        out.push_back(rungCellFor(ramp, r, ice));
    return out;
}

// A mark on a band's cell: on a light shade (░) the glyph in the cell's own
// colours, a few dots of its foreground over its background as the shade
// is (no colour change, so no IRC bytes); on a dark solid colour the glyph
// in the next lighter ramp colour. None on a medium or dark shade, where
// the mark would read as a hole, nor on a bright solid colour, which would
// need a bright background.
std::optional<Cell> mark(const Ramp& ramp, const Cell& cell, char32_t glyph) {
    Cell c = cell;
    c.ch = glyph;
    if (cell.ch == U'\u2591')
        return c;
    const std::optional<std::uint8_t> solid = solidColour(cell);
    if (!solid || *solid >= 8)
        return std::nullopt;
    const int i = ramp.indexOf(*solid);
    if (i < 0 || i + 1 >= int(ramp.colours.size()))
        return std::nullopt;
    c.fg = Color::indexed(ramp.colours[std::size_t(i + 1)]);
    c.bg = Color::indexed(*solid);
    return c;
}

} // namespace

// ground: the bands (above), with `texture` a scatter of . , ' ` marks, one
// cell in 12, by the seed.
Canvas ground(const Input& in) {
    const Ramp ramp = rampParam(in, "ramp");
    const bool texture = boolParam(in, "texture");
    const std::uint64_t seed = seedOf(in);
    const std::vector<Cell> row = bands(ramp, in.height, in.ice);
    Canvas cv(in.width, in.height);
    static constexpr char32_t kMarks[] = {U'.', U',', U'\'', U'`'};
    for (int y = 0; y < in.height; ++y)
        for (int x = 0; x < in.width; ++x) {
            Cell c = row[std::size_t(y)];
            const std::uint64_t h = hashAt(seed, 4, x, y);
            if (texture && h % 12 == 0)
                c = mark(ramp, c, kMarks[(h >> 8) % 4]).value_or(c);
            cv.at(x, y) = c;
        }
    return cv;
}

// water: the bands (above), and on every other row from the second ripple
// marks (~), runs of 2 to 4 cells starting where the seed says, about
// `ripples` cells in 100.
Canvas water(const Input& in) {
    const Ramp ramp = rampParam(in, "ramp");
    const int ripples = intParam(in, "ripples");
    const std::uint64_t seed = seedOf(in);
    const std::vector<Cell> row = bands(ramp, in.height, in.ice);
    Canvas cv(in.width, in.height);
    for (int y = 0; y < in.height; ++y) {
        int run = 0, still = 0;
        for (int x = 0; x < in.width; ++x) {
            Cell c = row[std::size_t(y)];
            if (y % 2 == 1) {
                const std::uint64_t h = hashAt(seed, 5, x, y);
                // a run is 3 cells on average, so a start in 300 per ripple;
                // two runs at least 2 cells apart, never one line with a gap
                if (run == 0 && still == 0 && int(h % 300) < ripples)
                    run = 2 + int((h >> 16) % 3);
                if (run > 0) {
                    if (--run == 0)
                        still = 3;
                    c = mark(ramp, c, U'~').value_or(c);
                } else if (still > 0) {
                    --still;
                }
            }
            cv.at(x, y) = c;
        }
    }
    return cv;
}

} // namespace bw::prefab::detail
