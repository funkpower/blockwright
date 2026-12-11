#pragma once
// How deep each cell of a shape sits: the distance to the nearest cell off
// it, for the form brush's arc and the soft brush's falloff (PLAN §10,
// "Shading").

#include "blockwright/brush.h"

#include <vector>

namespace bw {

// The sides of a mask the shape goes on past (FormOptions::openCanvasEdge):
// a cell beyond one of them, and beyond no side that is closed, counts as on
// the shape.
struct OpenSides {
    bool left = false, top = false, right = false, bottom = false;

    bool any() const { return left || top || right || bottom; }
    bool operator==(const OpenSides&) const = default;
};

// Each cell's exact Euclidean distance, in columns with a row counted as
// two (a cell is 8×16), to the nearest cell not in the shape, cells beyond
// the mask's edge included unless `open` says the shape goes on past that
// side; 0 off the shape. A shape with no cell off it anywhere is a very
// long way (over 1e8 columns) from its edge. Row-major, width × height.
// Linear in the shape's bounding box (Felzenszwalb and Huttenlocher's two
// passes of lower envelopes of parabolas). With `steps`, adds its work to
// it: each cell of the mask and of the padded box it reads, and each step
// of an envelope (a site looked at, a parabola dropped, an output cell, a
// move to the next parabola), at most 4 a cell of the box per pass.
// `steps` only in builds with the tests (BW_TEST_HOOKS).
#ifdef BW_TEST_HOOKS
std::vector<double> edgeDistance(const Mask& shape, long long* steps = nullptr);
std::vector<double> edgeDistance(const Mask& shape, const OpenSides& open, long long* steps = nullptr);
#else
std::vector<double> edgeDistance(const Mask& shape, const OpenSides& open = {});
#endif

} // namespace bw
