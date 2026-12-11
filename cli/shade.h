#pragma once
// `blockwright-cli shade`: one pass of a shading brush over a selection (a
// box, a mask or both), with the iCE colours the editor's brush would use
// on the same document: the ramp shade brush's rung step, or the form,
// despeckle, rim-light, bevel or glow brush.

#include "blockwright/ansi.h"
#include "blockwright/brush.h"
#include "blockwright/brushes/form.h"
#include "blockwright/brushes/shading.h"
#include "blockwright/edit.h"
#include "blockwright/lint.h"
#include "blockwright/project.h"
#include "blockwright/ramp.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bwcli {

// What a pass does: one a call.
enum class ShadeMode {
    Step,       // the ramp shade brush: every cell `steps` rungs lighter or darker
    Form,       // the form brush: the selection shaded as a dome, cylinder or plane
    Despeckle,  // the despeckle brush over the selection
    Rim,        // the rim-light brush over the selection
    Bevel,      // the bevel brush over the selection, an accent as Rim is
    Glow,       // the glow brush over the selection, an accent as Rim is
    Crease,     // the crease brush along a path, an accent as Rim is
};

struct ShadeOptions {
    bw::Ramp ramp;
    ShadeMode mode = ShadeMode::Step;
    // Step
    bw::ShadeDirection direction = bw::ShadeDirection::Lighten;
    int steps = 1;
    // Form: the shape and the Brush dock's Glint, Back light and Open edge
    // toggles
    bw::FormShape form = bw::FormShape::Dome;
    bool glint = false;
    bool backLight = false;
    bool openEdge = false;
    // Bevel: how many rings deep (bw::kMinBevelWidth-kMaxBevelWidth)
    int bevelWidth = 1;
    // Glow: how far the light reaches (bw::kMinGlowReach-kMaxGlowReach) and
    // how many of the ramp's top rungs are a light
    int glowReach = 2;
    int glowSource = 2;
    // Crease: the stroke's points (joined by 4-connected lines), how many
    // rungs the trough steps down (bw::kMinCreaseStrength-kMaxCreaseStrength)
    // and whether it goes to the ramp's darkest instead
    std::vector<std::pair<int, int>> path;
    int creaseStrength = 1;
    bool inkTrough = false;
    // Form, Rim, Bevel and Crease: where the light comes from (BrushSettings::lightDirection):
    // --light, else a project input's own (takeProjectLight), else
    // north-west (bw::project::kDefaultLight)
    std::optional<bw::Compass> light;
    // The selection: the box, the mask (the size of the canvas), both
    // (their intersection) or neither (the whole canvas).
    std::optional<bw::lint::Box> box;
    std::optional<bw::Mask> mask;
    // --ice: turn the document's iCE colours on before shading, so the brush
    // may write shades that need a bright background.
    bool ice = false;
    bool allowLossy = false;
    // The text encoding an .ans output is written in (--output-encoding),
    // which decides which glyphs it can hold.
    bw::TextEncoding encoding = bw::TextEncoding::Cp437;
};

struct Shaded {
    bw::CellEdit edit;  // already applied to the document
    // The box the pass covered and the check reads: the selection's bounds,
    // or the box clipped to the canvas when the selection is empty.
    bw::lint::Box box;
    // The input had iCE colours off and the document is now written with
    // them on (--ice, or bright backgrounds it already held).
    bool iceTurnedOn = false;
    // Cells that lost their blink when the document was opened as the editor
    // opens it (openAsEditor) and still don't blink once shaded, as the
    // editor counts them (lostBlinkCount); writeAnsi no longer counts them.
    int blinkDropped = 0;
    // Why a lossy result is refused, when the shading made it lossy; empty
    // when it was lossy before.
    std::string why;
};

// A mask piece's shape: every cell that isn't blank as transparent paste
// reads it (isBlank: a space or NUL on black without blink).
bw::Mask maskOf(const bw::Canvas& c);

// Shades `doc`, as parsed from the file, in place: opens it as the editor
// does (openAsEditor: iCE colours on for a bright background, which then
// stay on whatever the shading does, and blinking cells without their
// blink), turns iCE colours on with o.ice, then runs one pass of o.mode's
// brush over the selection with the document's iCE colours. With them off
// no cell is given a bright background, so the piece stays without iCE
// colours.
//
// Step paints every selected cell as a drag over it does (paintRegion).
// Form, Despeckle, Rim and Bevel are one full-strength stroke of a square tip
// covering the selection, as one dab over the selection does in the
// editor: the form brush shades the selection's shape (formRungs) lit from
// o.light and keeps its lint guard, so the pass adds no ladder finding the
// input didn't have; despeckle clears the specks its guard allows; the rim
// light lights the shape's edge cells that face o.light (an accent, not
// held to the lint, as the editor's default), and the bevel steps the
// edges facing o.light up a rung and the far ones down (an accent too, as
// the editor's default). Crease is one stroke through o.path's points, the
// ridge a rung up and the trough on the side away from o.light down (an
// accent, as the editor's default), kept to the selection. A selection
// wider or taller
// than the widest odd tip (255 cells) takes a dab per 255-cell square,
// rows from the top. Throws Failure when the box is off the canvas or the
// mask isn't the canvas's size.
Shaded shadeDocument(bw::AnsiDocument& doc, const ShadeOptions& o);

// A project input lights the pass from its own light (Project::light,
// #545) when --light didn't name one.
void takeProjectLight(ShadeOptions& o, const bw::project::Project& p);

} // namespace bwcli
