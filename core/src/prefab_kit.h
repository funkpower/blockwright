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
// As fail, for a preset that needs more room than the canvas has.
[[noreturn]] void failSize(const std::string& what);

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

// Lowers `rungs` (a w x h grid, row by row) until no two cells side by side
// in a row or a column are more than one rung apart: each cell becomes the
// least, over every cell, of that cell's rung plus the steps between them
// (the city-block distance). A gradient drawn from it never skips a rung.
void oneRungApart(std::vector<int>& rungs, int w, int h);

// Lowers by a rung each cell of `rungs` (a w x h grid, row by row, kept one
// rung apart as oneRungApart leaves it) above `floor` that is higher than
// every one of its neighbours, three or four of them in the grid: the
// lint's light speck. Each of those neighbours is a rung below it, so the
// cell comes down level with them, and no other cell is made higher or
// lower than all of its own.
void lowerLonePeaks(std::vector<int>& rungs, int w, int h, int floor);

// Lowers cells of `rungs` (a w x h grid, kept one apart) above `floor` so no
// rung is a step of more than 3 cells across a row or down a column where
// it is also longer than 3 the other way: a step is a run of one rung with a
// lower rung at one end and a higher at the other, and its cells at the
// lower end drop a rung. The lint's wide rung.
void narrowWideRungs(std::vector<int>& rungs, int w, int h, int floor);

// Clamps each value of `v` but the ends between its two neighbours', until
// none is above or below both: on a row of heights no column stands alone
// as a spike or a notch, which reads as a break in a line.
void noLoneSpikes(std::vector<int>& v);

// A hash of `seed`, a stream (what the number is for) and a place.
std::uint64_t hashAt(std::uint64_t seed, std::uint64_t stream, std::int64_t a, std::int64_t b = 0);

// Value noise: at whole multiples of `period` a hash of the seed and the
// stream picks a value from 0 to `amplitude`, linear between them.
int valueNoise(std::uint64_t seed, std::uint64_t stream, int at, int period, int amplitude);

Canvas sunMoon(const Input& in);
Canvas mountains(const Input& in);
Canvas treeLine(const Input& in);
Canvas ground(const Input& in);
Canvas water(const Input& in);
Canvas smoke(const Input& in);
Canvas fire(const Input& in);
Canvas figures(const Input& in);

} // namespace bw::prefab::detail
