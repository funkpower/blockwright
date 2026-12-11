#pragma once
// Smart prefabs (PLAN §12): generators built into Blockwright. A smart
// prefab's generator layer runs `blockwright-cli prefab <kind>` (its
// generator.json is spec(kind)), and the CLI draws it with render here; the
// app links the same code for Library thumbnails and File > New from
// Scene…. The drawing is C++ in core, so nothing beyond Blockwright needs
// installing on any platform.
//
// The same input gives the same cells, and the same bytes, everywhere: any
// randomness comes from an explicit integer hash (splitmix64) of the seed
// and the cell, and every placement is integer maths, never a standard
// library distribution, whose output differs between C++ libraries.

#include "blockwright/canvas.h"

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace bw::prefab {

// A kind that isn't one, input that isn't the §7 stdin object, a parameter
// its spec refuses, or a value the kind can't draw with. The message says
// why.
class PrefabError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// A preset that is valid but needs more room than the canvas it was given
// (a figure taller or a row of figures wider than the layer).
class PrefabSizeError : public PrefabError {
public:
    using PrefabError::PrefabError;
};

// The program and the subcommand a prefab's command starts with:
// ["blockwright-cli", "prefab", <kind>].
inline constexpr std::string_view kProgram = "blockwright-cli";
inline constexpr std::string_view kSubcommand = "prefab";

// The kinds built in, in the order --list prints them: "sky", "stars",
// "sun-moon", "mountains", "tree-line", "ground", "water", "smoke", "fire",
// "figures".
const std::vector<std::string>& kinds();
bool known(std::string_view kind);

// Whether `command` is exactly {"blockwright-cli", "prefab", <a known
// kind>}: the program by that bare name (no directory, no ".exe"), and no
// other argument.
bool isPrefabCommand(const std::vector<std::string>& command);

// The kind's generator.json: {"command": ["blockwright-cli", "prefab",
// kind], "key": 0, "params": [...]}, read by generator::parseSpec like any
// other. Throws PrefabError for an unknown kind, naming the kinds.
std::string spec(std::string_view kind);

// Whether `paramsJson` (a params.json object) is a preset `kind` can draw:
// what render checks of its params (the kind's spec, generator::checkedParams:
// types, ranges and allowed values; sky's `time` one of dawn, day, dusk or
// night; stars' and figures' `colour` not 0), and no key the spec doesn't declare. The
// Library's smart prefab entries are held to it. Throws PrefabError naming
// the problem.
void checkPreset(std::string_view kind, std::string_view paramsJson);

// The kind drawn for `input`, the one line of JSON a generator reads on
// stdin (generator.h): {"canvas": {"width", "height", "ice"}, "layer":
// {"id", "name", "x", "y", "width", "height"}, "params": {...}}. The cells
// are the layer's size (the canvas's where the layer has none), each
// declared parameter params lacks taking its default. Throws PrefabError.
//
// - sky: a vertical gradient on the ramp `ramp` from the top row down to
//   the row above `horizon`, darker at the top, a rung (ramp.h) a row at
//   the least; `time` picks the part of the ramp: night its darker half,
//   dusk all of it, dawn all but its darkest colour, day its lighter half.
//   With more rungs than rows it shows the lightest that fit, so no rung is
//   skipped; with more rows than rungs a shade rung is at most 3 rows and
//   the solid colours take the rest. Without iCE a shade that would need a
//   bright background is drawn as its nearest solid colour. The horizon row
//   and below are blank on the key colour (black), so the layers below
//   show, and so is a row at the ramp's black.
// - stars: a star field over the key colour: each cell holds a star with a
//   chance of `density` in 1000 (none beside another on its row), a hash
//   of `seed` and the cell picking which and which glyph (· . + *), each in
//   `colour`. Colour 0, the key colour, is refused: those stars would not
//   show.
// - sun-moon: a disc of `radius` columns (half that in rows, as cells are
//   twice as tall as wide) centred on column `x`, row `y`, in half blocks
//   of the lightest colour of the ramp `glow`, with `halo` rows of glow
//   around it stepping down the ramp a rung at a time. `body` is sun or
//   moon; a moon shows `phase` percent lit (100 full, 0 new), lit from the
//   right, its dark side blank so the sky shows through. Every distance is
//   integer: a disc test on half-cell pixels and a chamfer distance for the
//   glow.
// - mountains: a ridge line from ridged value noise (octaves of a hash of
//   `seed`; `roughness` sets how much the finer octaves count), at most
//   `height` rows above the layer's bottom and filled down to it, its
//   slopes in a lit and a shaded colour from the ramp `ramp`. Above the
//   ridge is blank.
// - tree-line: a row of trees standing on the layer's bottom row, pines and
//   round crowns on brown trunks in green and light green; `depth` far,
//   mid or near sets their size (far trees are the shortest), `density`
//   the percent of places with a tree and `seed` which, how tall and how
//   wide. Above and between the trees is blank.
// - ground: the whole layer in bands down the ramp `ramp`, lightest at the
//   top; with `texture`, a hash of `seed` and the cell scatters marks
//   (. , ' `) on its plain cells.
// - water: the whole layer in bands down the ramp `ramp`, lightest at the
//   top, with runs of ripples (~) on every other row, `ripples` starts in
//   100 cells, placed by a hash of `seed`.
// - smoke: a plume rising from the middle of the layer's bottom row, at
//   most `height` rows, leaning `drift` percent of a column a row to the
//   right (negative to the left) and wavering by a hash of `seed`. It
//   widens as it rises and thins: its middle climbs the ramp `ramp` to its
//   seventh rung at the bottom and falls to the first at the top, stepping
//   down a rung a cell to its edges. Around it is blank.
// - fire: flames `width` columns wide and at most `height` rows tall in the
//   middle of the layer's bottom row, their tongues' heights a hash of
//   `seed`. The edge is the ramp `ramp`'s second colour, solid, and each
//   cell further in is a rung hotter, up to the ramp's top in the core.
//   Around it is blank.
// - figures: `count` standing figures in half blocks of `colour` on the
//   layer's bottom row, silhouettes 7 columns by 7 rows at `scale` 1 and
//   `scale` times that, each in its own share of the width, its place in
//   it and its pose (standing, an arm raised, hands on hips, feet apart) a
//   hash of `seed`. No two touch. Figures that don't fit are refused,
//   saying the columns or rows they need; colour 0 is refused as for stars.
// Without iCE, a band or glow shade that needs a bright background is drawn
// as its nearest solid colour, as for sky.
Canvas render(std::string_view kind, std::string_view input);

// render's cells as the CLI writes them on stdout: a CP437 .ans with a SAUCE
// record giving the size and iCE, and no date, so the same input gives the
// same bytes on every day too. Throws PrefabError.
std::string renderAns(std::string_view kind, std::string_view input);

// splitmix64's output function: a 64-bit hash with every input bit reaching
// every output bit, the same on every platform.
std::uint64_t mix64(std::uint64_t x);

} // namespace bw::prefab
