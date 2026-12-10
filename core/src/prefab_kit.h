#pragma once
// What the smart prefab kinds share (prefab.h): the input as render reads it,
// the parameter lookups, the key-colour blank, the rungs of a band of rows,
// and a grid of half-block pixels. Integer maths only, so every kind draws
// the same cells on every platform.

#include "blockwright/canvas.h"
#include "blockwright/generator.h"
#include "blockwright/prefab.h"
#include "blockwright/ramp.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace bw::prefab::detail {

[[noreturn]] void fail(const std::string& what);

// What render reads of the input: the cells' size, iCE, and the params as
// the kind's spec takes them.
struct Input {
    int width = 0, height = 0;
    bool ice = true;
    std::map<std::string, generator::ParamValue> params;
};

int intParam(const Input& in, const std::string& name);
bool boolParam(const Input& in, const std::string& name);
const std::string& textParam(const Input& in, const std::string& name);
// The named ramp the param holds (the spec reader has checked the name).
Ramp rampParam(const Input& in, const std::string& name);

// A blank on the key colour (black): a layer below shows through it.
Cell blank();
bool brightBackground(const Cell& c);

// The rung of each of `rows` rows from `lo` to `hi` (rungs on one ramp),
// the first row darkest: each rung a band of rows, every shade rung at most
// 3 rows; with fewer rows than rungs, the lightest rungs that fit, one row
// each.
std::vector<int> bandRungs(int rows, int lo, int hi);

// The cell for rung `r` on `ramp`; without iCE a shade that would need a
// bright background is its nearer solid colour (a medium shade the darker).
Cell rungCellFor(const Ramp& ramp, int r, bool ice);

// The whole-number square root, rounded down.
std::int64_t isqrt(std::int64_t v);

// A grid of half-block pixels the size of a layer (two to a cell), each a
// palette colour or -1 for none. cells() writes them as pixel cells, a cell
// with neither pixel the key-colour blank and black drawn inside a shape a
// black █, not a hole.
struct Pixels {
    int w, h;  // in pixels: h is twice the rows
    std::vector<int> p;
    Pixels(int width, int rows);
    bool in(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < h; }
    int at(int x, int y) const { return in(x, y) ? p[std::size_t(y) * std::size_t(w) + std::size_t(x)] : -1; }
    void set(int x, int y, int c) {
        if (in(x, y))
            p[std::size_t(y) * std::size_t(w) + std::size_t(x)] = c;
    }
    Canvas cells(bool ice) const;
};

Canvas sunMoon(const Input& in);
Canvas mountains(const Input& in);
Canvas treeLine(const Input& in);
Canvas ground(const Input& in);
Canvas water(const Input& in);

} // namespace bw::prefab::detail
