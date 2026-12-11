#pragma once
// Glow brush (PLAN §10, "Shading"): a light's colour spilling into the dark
// beside its source, as a short ladder in that light's hue, so a lamp, a
// moon, a screen or a lens lights what is next to it without a halo ring.
//
// The source is the cells of the stroke's ramp at or above the source rung:
// the ramp's top `sourceRungs` rungs (2 by default: the top colour and the
// shade next below it), read as they show with the stroke's iCE setting. A
// source cell anywhere on the canvas lights the cells under the stroke
// within its reach: a cell (dx, dy) from it with dx² + (2·dy)² ≤ reach², a
// row counting as two columns, so a reach of 2 is two columns either side
// and one row above and below. Such a cell's glow rung is the source's rung
// less its distance in cells, max(|dx|, |dy|): the rung next below the
// source a cell away, then one rung a cell down to the ground. Where several
// sources reach a cell the strongest glow wins. A rung at or below the
// ground is no glow: the ladder runs out there.
//
// A cell under the stroke takes its glow rung when it is darker: on the
// ramp (black is its ground) below that rung, it steps up to it (stepRung,
// so iCE off writes no bright background); a cell on another named ramp
// (another glow's hue) is judged on the cell the glow would write there
// (its rung built up from black by stepRung, keeping the cell's underline,
// bold and italic): it is written only when its rung, as a share of the
// ramp's top rung, is more than a rung above the cell's own on every other
// ramp it is on (the ramps differ in length), and it shows brighter than
// the cell by perceived brightness. So where two glows meet the stronger
// wins and, within a rung, the first stays (no hues are blended). A cell
// only climbs its own ramp's ladder (on sunset, whose colours run by hue,
// that can show a little darker), a source cell never changes, and cells on no ramp (text,
// half blocks, other colours, blinking cells) are left as they are. Since
// a glow rung falls one rung a cell, no cell next to the source is set
// darker than the cell beyond it: no outline, no ring.
//
// All the arithmetic is on integers. The canvas is read as it was before
// the stroke, so one stroke changes a cell once however often it passes.
// It ignores strength and pressure.

#include "blockwright/brush.h"
#include "blockwright/ramp.h"

#include <optional>

namespace bw {

constexpr int kMinGlowReach = 1, kMaxGlowReach = 6, kDefaultGlowReach = 2;
constexpr int kMinGlowSource = 1, kMaxGlowSource = 8, kDefaultGlowSource = 2;

// The glow rung sources on `canvas` give (x, y) (above), or empty where no
// source reaches it or the ladder has run out. Reach and source are clamped
// to their ranges. It doesn't say whether the cell takes it: see GlowBrush.
std::optional<int> glowRung(const Canvas& canvas, const Ramp& ramp, int x, int y, int reach = kDefaultGlowReach,
                            int sourceRungs = kDefaultGlowSource, bool ice = true);

// The glow brush's Tool Options, as a steps file sets them.
struct GlowOptions {
    int reach = kDefaultGlowReach;
    int source = kDefaultGlowSource;
    friend bool operator==(const GlowOptions&, const GlowOptions&) = default;
};

// Glow brush (above). With keepLint (Tool Options' "Keep the lint clean";
// the tool and `cli shade --glow` run with it off, as the rim light's and
// the bevel's do, and only this constructor's default has it on) each stamp
// is judged by the stroke's lint guard (StrokeLint, guard.h) as the bevel's
// is: a cell whose glow would add a finding to the stroke's start stays as
// it is, and is tried again only by a later stamp that would light a cell
// beside it.
//
// Symmetry follows the bevel's rule. Without keepLint each image of a dab is
// stamped on its own, so each mirrored copy glows from the sources beside
// it, whether or not the canvas has a twin there. With keepLint, under a
// mirror (X, Y or both) a cell glows only with its whole orbit, every image
// unpainted, selected and given the same cell; so a symmetric canvas stays
// symmetric and a source with no twin across the mirror lights nothing.
// Under radial symmetry each image is stamped on its own either way.
class GlowBrush : public Brush {
public:
    GlowBrush(Ramp ramp, int reach = kDefaultGlowReach, int sourceRungs = kDefaultGlowSource, bool keepLint = true);

    std::string_view name() const override { return "glow"; }
    void dab(Stroke& stroke, const Dab& d, int size, double strength) const override;
    std::optional<Cell> paintCell(const Stroke& stroke, int x, int y, double strength) const override;

    int reach() const { return reach_; }
    int sourceRungs() const { return source_; }

private:
    Ramp ramp_;
    int reach_;
    int source_;
    bool keepLint_;
};

} // namespace bw
