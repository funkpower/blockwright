#pragma once
// Crease brush (PLAN §10, "Detail"): a fold (cloth, bark, a rock seam)
// drawn as a one-cell lit ridge with a dark trough beside it on the side
// away from the light, in one stroke.
//
// The ridge is the stroke's path: the 4-connected line the stroke joins its
// dabs with (brush.h), one cell wide whatever the brush's size and tip. Each
// ridge cell steps one rung up the ramp (stepRung, so iCE off writes no
// bright background).
//
// The trough runs beside it. At each ridge cell the stroke's local way is
// read from the path two cells back to two cells on (fewer at the ends), the
// side perpendicular to it that faces away from the light
// (BrushSettings::lightDirection) is the dark side, and the trough cell is
// the cell next to the ridge cell that way, a diagonal one included. Where
// the light runs along the fold (a vertical fold under a north light) there
// is no side away from it, and that stretch has no trough. Two trough cells
// in a row that touch only at a corner are joined by the corner cell off the
// ridge (the one further to the dark side when both are), so the trough of a
// diagonal or slanting fold is a 4-connected stair, as the ridge is, never a
// row of lone corner cells. A ridge cell is never a trough cell.
//
// A trough cell steps `strength` rungs down (1 or 2), or with ink trough on
// goes to the ramp's darkest rung. Only cells on the ramp change; text, half
// blocks and colours the ramp doesn't have stay as they are. Each cell is
// read as it was before the stroke, so one stroke steps a cell once however
// often it passes.
//
// The trough of the last two cells drawn depends on where the stroke goes
// next, so the brush works the crease out afresh from the whole path at
// every dab and writes only what changed: the preview shows the crease as
// it will be if the stroke ends there. A dab that isn't 4-adjacent to the
// last (a new segment) starts a new fold.
//
// Under symmetry each image of the stroke is a path of its own, creased by
// the same (unmirrored) light.

#include "blockwright/brush.h"
#include "blockwright/ramp.h"

#include <utility>
#include <vector>

namespace bw {

constexpr int kMinCreaseStrength = 1, kMaxCreaseStrength = 2;

// The crease brush's Tool Options, as a steps file sets them.
struct CreaseOptions {
    int strength = kMinCreaseStrength;
    bool inkTrough = false;
    friend bool operator==(const CreaseOptions&, const CreaseOptions&) = default;
};

struct CreaseCells {
    std::vector<std::pair<int, int>> ridge;   // (x, y), in path order, each once
    std::vector<std::pair<int, int>> trough;  // (x, y), in path order, each once
};

// The ridge and trough cells (above) of one fold along `path`, a run of
// 4-connected cells in stroke order (a repeated cell is read once), lit from
// `light`. Cells may lie off any canvas: the caller keeps to its own.
CreaseCells creaseCells(const std::vector<std::pair<int, int>>& path, Compass light);

// Crease brush (above). With keepLint (Tool Options' "Keep the lint clean";
// the tool and `cli shade --crease` run with it off, as the rim light's and
// the bevel's do, and only this constructor's default has it on) every
// change is judged by the stroke's lint guard (StrokeLint, guard.h): the
// ridge before the trough, so where the two together would add a finding
// the ridge stays; a cell whose change would add a finding to the stroke's
// start (a ridge cell that would be a speck, a trough a rung skip) stays as
// it was at the stroke's start (not as an earlier dab left it), and is tried
// again only at a later dab that changes a cell beside it. Under a mirror a
// cell is judged with its images, as the rim light's are, so a symmetric
// canvas stays symmetric.
class CreaseBrush : public Brush {
public:
    CreaseBrush(Ramp ramp, Compass light, int strength = 1, bool inkTrough = false, bool keepLint = true);

    std::string_view name() const override { return "crease"; }
    void dab(Stroke& stroke, const Dab& d, int size, double strength) const override;

    int strength() const { return strength_; }
    bool inkTrough() const { return inkTrough_; }

private:
    Ramp ramp_;
    Compass light_;
    int strength_;
    bool inkTrough_;
    bool keepLint_;
};

} // namespace bw
