// The figures smart prefab (prefab.h): generic standing figures in half
// blocks, silhouettes in one colour. Integer placement, the randomness a
// hash of the seed: the same cells on every platform.

#include "prefab_kit.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace bw::prefab::detail {

namespace {

// The poses at scale 1: 7 pixels wide, 14 tall (7 rows), '#' drawn. Each is
// one piece side by side (no part joined only at a corner), so a figure is
// one shape at any scale. At scale 1 the neck (the third pixel row) is drawn
// as wide as the head row above it: one pixel wide, it would be a lone full
// block in the line of half blocks the shoulders make, a break in a line to
// the lint.
constexpr int kPoseW = 7, kPoseH = 14;
using Pose = std::array<std::string_view, kPoseH>;
constexpr std::array<Pose, 4> kPoses{{
    // standing, arms down
    {"..###..", "..###..", "...#...", "#######", "#.###.#", "#.###.#", "#.###.#",
     "..###..", "..#.#..", "..#.#..", "..#.#..", "..#.#..", "..#.#..", ".##.##."},
    // one arm raised
    {"..###.#", "..###.#", "...#..#", "#######", "#.###..", "#.###..", "#.###..",
     "..###..", "..#.#..", "..#.#..", "..#.#..", "..#.#..", "..#.#..", ".##.##."},
    // hands on hips
    {"..###..", "..###..", "...#...", "#######", "#.###.#", "#.###.#", "#######",
     "..###..", "..#.#..", "..#.#..", "..#.#..", "..#.#..", "..#.#..", ".##.##."},
    // feet apart
    {"..###..", "..###..", "...#...", "#######", "#.###.#", "#.###.#", "#.###.#",
     "..###..", ".##.##.", ".#...#.", ".#...#.", "##...##", "#.....#", "#.....#"},
}};

} // namespace

// figures: `count` figures standing on the layer's bottom row, each in a
// slot of an even share of the width, placed in it by the seed with at
// least a column clear on its right, two at an odd scale (a figure's arms are
// two cells thick at an even scale; at an odd one a single column between two
// shoulder lines reads as a one-cell break); the seed picks each
// one's pose. A figure is 7 columns by 7 rows at scale 1, every pixel
// `scale` pixels square. Too many or too large to fit is refused, saying
// what they need.
Canvas figures(const Input& in) {
    const int count = intParam(in, "count");
    const int scale = intParam(in, "scale");
    const int colour = intParam(in, "colour");  // never 0: drawParams refused it
    const std::uint64_t seed = mix64(std::uint64_t(std::int64_t(intParam(in, "seed"))));
    const int fw = kPoseW * scale, rows = kPoseH * scale / 2;
    if (rows > in.height)
        failSize("a figure at scale " + std::to_string(scale) + " is " + std::to_string(rows) +
             " rows tall; the layer has " + std::to_string(in.height));
    const int clear = scale % 2 == 1 ? 2 : 1;  // columns clear on a figure's right
    const std::int64_t need = std::int64_t(count) * (fw + clear);
    if (need > in.width)
        failSize(std::to_string(count) + (count == 1 ? " figure" : " figures") + " at scale " + std::to_string(scale) +
             (count == 1 ? " needs " : " need ") + std::to_string(need) + " columns; the layer has " + std::to_string(in.width));

    Pixels px(in.width, in.height);
    const int slot = in.width / count;
    const int spare = slot - fw - clear;  // columns to place a figure in its slot, never negative: need <= width
    for (int i = 0; i < count; ++i) {
        const std::uint64_t hh = hashAt(seed, 7, i);
        const Pose& pose = kPoses[hh % kPoses.size()];
        const int left = i * slot + int((hh >> 8) % std::uint64_t(spare + 1));
        const int top = px.h - kPoseH * scale;
        for (int y = 0; y < kPoseH * scale; ++y) {
            const std::size_t py = std::size_t(y / scale);
            const std::string_view row = pose[scale == 1 && py == 2 ? 1 : py];
            for (int x = 0; x < fw; ++x)
                if (row[std::size_t(x / scale)] == '#')
                    px.set(left + x, top + y, colour);
        }
    }
    return px.cells(in.ice);
}

} // namespace bw::prefab::detail
