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

// The program and the subcommand a prefab's command starts with:
// ["blockwright-cli", "prefab", <kind>].
inline constexpr std::string_view kProgram = "blockwright-cli";
inline constexpr std::string_view kSubcommand = "prefab";

// The kinds built in, in the order --list prints them: "sky", "stars".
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
// night; stars' `colour` not 0), and no key the spec doesn't declare. The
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
Canvas render(std::string_view kind, std::string_view input);

// render's cells as the CLI writes them on stdout: a CP437 .ans with a SAUCE
// record giving the size and iCE, and no date, so the same input gives the
// same bytes on every day too. Throws PrefabError.
std::string renderAns(std::string_view kind, std::string_view input);

// splitmix64's output function: a 64-bit hash with every input bit reaching
// every output bit, the same on every platform.
std::uint64_t mix64(std::uint64_t x);

} // namespace bw::prefab
