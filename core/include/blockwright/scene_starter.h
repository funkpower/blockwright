#pragma once
// The Scene Starter (PLAN §12, File > New from Scene…): a new project with
// one generator layer per chosen band, bottom first, for a time of day and a
// horizon row. Each layer is a smart prefab's (prefab.h): its generator.json
// is prefab::spec(kind), so its command is exactly `blockwright-cli prefab
// <kind>` and runs without the trust question when the shipped CLI is found
// (generator::runsBundledPrefab; with none, New from Scene asks once),
// and its params.json is set from the time of day and the horizon. Each layer
// is run once for its cells, as Add Generator Layer runs one.
//
// Layers, bottom first, with the layer's name, the prefab kind and where the
// layer sits (W the canvas's columns, R its rows, H the horizon row: the
// first row of the ground, so rows 0 to H-1 are sky):
//
//   Sky              sky         the whole canvas; `time` and `horizon` set
//   Sun / Moon       sun-moon    rows 0 to H-1; a moon at night, a sun else
//   Stars            stars       rows 0 to H-1
//   Mountains        mountains   half of H rows (at least 1), its bottom on H
//   Tree line (far)  tree-line   3 rows at most, its bottom on H
//   Tree line (mid)  tree-line   6 rows at most, its bottom on H
//   Tree line (near) tree-line   11 rows at most, its bottom on H
//   Ground           ground      rows H to R-1
//   Water            water       rows H to R-1, or the lower half of them
//                                when Ground is there too
//   Fire             fire        20 columns (W/2 at most) by 10 rows (fewer
//                                at the top of a short canvas), centred on
//                                column W/3, its bottom row in the middle of
//                                the rows below H
//   Smoke            smoke       12 rows, W/4 columns (24 at most), centred on
//                                column W/3, its bottom row H, or the row above
//                                Fire's flames when Fire is on
//   Figures          figures     3 figures at scale 2 (scale 1 under 14 rows,
//                                none under 7), 7 rows a scale high, on the
//                                canvas's last row
// Smoke, fire and figures are off by default and take the prefabs' other
// defaults (ramps, drift, colour 8) with seed 1, as every band's seed is.
//
// Time of day sets the sky's `time` and ramp (dawn and dusk sunset, day and
// night sea), the body (a sun at dawn, day and dusk, a moon at night, lit
// 70%), where it sits (dawn left, day centre and high, dusk right, night
// right and high, a dawn or dusk sun just above the horizon) and the star
// density (more at night than at dusk).

#include "blockwright/generator.h"
#include "blockwright/irc_view.h"
#include "blockwright/project.h"

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace bw::sceneStarter {

// An option the starter can't build with. The message says which and why.
class SceneStarterError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

enum class Time { Dawn, Day, Dusk, Night };

// "dawn", "day", "dusk" or "night": the sky's `time`.
std::string_view timeName(Time time);

struct Bands {
    bool sky = true;
    bool sunMoon = true;
    bool stars = true;
    bool mountains = true;
    bool treeLines = true;  // the far, mid and near layers
    bool ground = true;
    bool water = true;
    // Off by default, so a starter's output is unchanged unless one is on.
    bool smoke = false;
    bool fire = false;
    bool figures = false;

    bool operator==(const Bands&) const = default;
};

// The bands a dialog starts with: every one but the stars, which only dusk
// and night start with.
Bands defaultBands(Time time);

inline constexpr int kMinRows = 2;
inline constexpr int kMaxRows = 120;

struct Options {
    Time time = Time::Night;
    int width = 80;  // 80 or 120
    int rows = 25;   // kMinRows to kMaxRows
    // The first row below the sky, 1 to rows - 1: sky, sun, moon and stars
    // are above it, ground and water on and below it.
    int horizon = 16;
    Bands bands;
};

// The horizon a canvas of `rows` starts with: about two thirds down (16 of
// 25), within 1 to rows - 1.
int defaultHorizon(int rows);

// The layers `options` builds, bottom first: their names.
std::vector<std::string> layerNames(const Options& options);

// The project: a canvas of options.width by options.rows with iCE on and the
// layers above, each run once. Throws SceneStarterError for a width that
// isn't 80 or 120, rows outside kMinRows..kMaxRows, a horizon outside
// 1..rows-1, or no band chosen, and generator::GeneratorError when a layer's
// run fails.
project::Project build(const Options& options, const generator::RunOptions& run = {});

// The lines of `project`'s composite that the ascii script cuts at `budget`
// bytes (irc::txtOverBudget over irc::encodeCanvas) with the default options:
// padded, no fit, no shade swap. Export IRC Text measures with the IRC menu's
// current options, which File > New from Scene… follows instead. A 120-column scene can start with some: its
// sky rows are 360 bytes of one shade glyph, so a tree line or a star over
// one passes the 407 of EFnet/WeeChat. File > New from Scene… says so.
std::vector<irc::TxtLineSize> linesOverBudget(const project::Project& project, std::size_t budget);

} // namespace bw::sceneStarter
