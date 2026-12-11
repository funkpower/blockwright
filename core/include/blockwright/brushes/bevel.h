#pragma once
// Bevel brush (PLAN §10, "Detail"): a hard-edged form (a crate, a panel, an
// armour plate, a carved letter) shaded as solid planes, with a lit edge on
// the side facing the light and a dark edge on the far side, in one stroke.
//
// It reads the shape as the rim light does (brushes/detail.h): the cells on
// the ramp other than its ground, as they show with the stroke's iCE
// setting, and the half-block fringes at its rim. Outside is a cell on the
// canvas that isn't in the shape, or a fringe (a fringe can't take a rung,
// so the bevel falls on the full cells in from it, as the rim light's does).
// Off the canvas is not outside: a shape running off the frame has no bevel
// there.
//
// The edge is the shape's cells with outside among their eight neighbours.
// A cell's sides are read from its four neighbours across a side (above,
// below, left, right), or where none of those is outside, from its four
// diagonal neighbours, a diagonal counting for both sides it touches (the
// one up and to the left is above and to the left): so a 45° edge is a
// 4-connected two-cell stair, not a dotted diagonal. The sides are judged
// in a fixed order, the light's own axes: from a north-west light, outside
// above lights the cell, else outside below darkens it, else outside to the
// left lights it, else outside to the right darkens it. Other lights take
// the same order on their own sides (from the south-east: below, above,
// right, left), the vertical side first, so the underside of a slant facing
// across the light is dark, not a row of lone lit cells; a light from N, S,
// E or W judges only its own axis, and the sides along it stay as they
// are. A lit cell goes one rung up the ramp, a dark one one rung down
// (stepRung, so iCE off writes no bright background); the dark step never
// reaches the ground, so the shape keeps its outline. Cells inside keep
// their rung.
//
// Width 2 bevels a second ring: the edge of the shape with its edge taken
// off, read by the same rules (the first ring counting as outside), so a
// rectangle gets two nested mitred bands.
//
// The canvas is read as it was before the stroke, so one stroke steps a
// cell once however often it passes. It ignores strength and pressure.

#include "blockwright/brush.h"
#include "blockwright/ramp.h"

namespace bw {

constexpr int kMinBevelWidth = 1, kMaxBevelWidth = 2;

// The bevel brush's Tool Options, as a steps file sets them.
struct BevelOptions {
    int width = kMinBevelWidth;
    friend bool operator==(const BevelOptions&, const BevelOptions&) = default;
};

// The step the bevel gives (x, y) of `canvas` from a light from `light`,
// `width` rings deep (1 or 2; others are clamped): 1 lit, -1 dark, 0 left as
// it is (off the shape, a fringe, inside, or an edge whose outside lies
// across the light).
int bevelStep(const Canvas& canvas, const Ramp& ramp, int x, int y, Compass light, int width = 1, bool ice = true);

// Bevel brush (above). With keepLint (Tool Options' "Keep the lint clean";
// the tool and `cli shade --bevel` run with it off, as the rim light's do,
// and only this constructor's default has it on) each stamp is judged by
// the stroke's lint guard (StrokeLint, guard.h) as the rim light's is: a
// cell whose step would add a finding to the stroke's start stays as it
// is, and is tried again only by a later stamp that would step a cell
// beside it. A stamp's lit cells are judged before its dark ones, so where
// the two together would add a finding the lit edge stays: the lint reads
// lit edge, face and dark edge across a face as a gradient, and a face more
// than three cells across (both ways) as a rung too wide, so on a flat face
// that large the dark edge gives way (PLAN §10, "Known limits of the
// bevel").
//
// Symmetry follows the rim light's rule. Without keepLint each image of a
// dab is stamped on its own, by the same (unmirrored) light, so each copy
// gets its own bevel whether or not the shape has a twin under it. With
// keepLint, under a mirror (X, Y or both) a cell steps only with its whole
// orbit, every image the mirror makes of it unpainted, selected and stepped
// the same way by the same light; so a symmetric canvas stays symmetric,
// a shape with no mirror twin is left as it is, and a centred shape's
// sides, lit on one side and dark on the other, stay. Under radial symmetry
// each image is stamped on its own either way.
class BevelBrush : public Brush {
public:
    BevelBrush(Ramp ramp, Compass light, int width = 1, bool keepLint = true);

    std::string_view name() const override { return "bevel"; }
    void dab(Stroke& stroke, const Dab& d, int size, double strength) const override;
    std::optional<Cell> paintCell(const Stroke& stroke, int x, int y, double strength) const override;

    int width() const { return width_; }

private:
    Ramp ramp_;
    Compass light_;
    int width_;
    bool keepLint_;
};

} // namespace bw
