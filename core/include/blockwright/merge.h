#pragma once
// Layer > Merge Down (PLAN §5, Merge Down): a layer and the one under it
// made one layer, through the compositor (composite.h), so the merged layer
// shows what the two showed.
//
// The upper layer is first baked as Bake Layer bakes it (bake(), layer.h):
// a text layer's drawn cells, a generator's cached output, a drawn style's
// styled cells. The lower one must be a cells layer whose style, if any,
// the compositor doesn't draw; it keeps its id, name, mode, locks and
// visibility, and grows to hold its own bounds and every cell the baked
// upper layer writes (a cell the upper leaves transparent outside the lower
// layer adds nothing, and a live text layer can be as wide as its wrap
// width; see mergedBounds). The merge is refused
// (mergeProblem) wherever one layer couldn't show what the two did over
// whatever lies under them:
// - either layer hidden or locked;
// - the lower layer not a plain cells layer, or the upper a reference layer
//   (it has no cells, and the compositor skips it);
// - an upper layer that doesn't replace whole cells (chars-only,
//   colours-only, or pixels, which re-pick the half blocks under them) over
//   a lower one in the normal mode, where the upper writes on a cell the
//   lower leaves transparent: what it shows there comes from the layers
//   under both;
// - a lower layer in chars-only or colours-only mode under an upper one in
//   another mode, or a pixel layer;
// - a merged layer over project::kMaxLayerCells cells or 65,535 a side.
// Pixels and drawn styles are laid with the iCE setting given, as Bake draws
// a style. What the merged layer can't carry over (a text layer's cells are
// text, which no pixel layer above covers; a styled pixel layer never covers
// text below; a wide pair below coloured by both layers takes the colours
// laid last) can change what the stack shows, so a merge is checked last
// against the whole stack (mergeKeepsPicture) and refused where it would.

#include "blockwright/composite.h"
#include "blockwright/layer.h"

#include <optional>

namespace bw {

enum class MergeProblem {
    Hidden,      // either layer is hidden
    Locked,      // either layer is locked
    LowerKind,   // the lower layer isn't a cells layer, or its style is drawn
    UpperKind,   // the upper layer is a reference layer
    Mode,        // the modes can't be one mode
    Uncovered,   // the upper layer writes where the lower one is transparent
    TooLarge,    // the merged layer would be over a layer's limits
};

// Why `upper` can't be merged into `lower` (the layer just under it), or
// nothing when it can. With `cells` false only the properties are checked
// (cheap: a menu's enabled state); Uncovered and TooLarge need the cells.
std::optional<MergeProblem> mergeProblem(const Layer& lower, const Layer& upper, bool cells = true, bool ice = true);

// The canvas rectangle the merged layer covers: `lower`'s bounds and the
// cells baked `upper` writes. Only for layers mergeProblem passed.
CellRect mergedBounds(const Layer& lower, const Layer& upper, bool ice = true);

// `upper` merged into `lower`, which mergeProblem must have passed: the
// lower layer's properties, at mergedBounds, and
// cells the two layers composited over a transparent ground (iCE `ice`).
// A cell neither layer writes keeps the lower layer's own cell, transparent
// outside it.
Layer mergeLayers(const Layer& lower, const Layer& upper, bool ice = true);

// Whether `stack` composites (with `options`) the same with `merged`, the
// layer at `upper` merged into the one under it (mergeLayers), in place of
// those two: compared over the canvas cells either layer or the merged one
// covers, and a column either side of them (a wide pair's colours can come
// from the cell beside it). `upper` must be above the bottom layer.
bool mergeKeepsPicture(const LayerStack& stack, std::size_t upper, const Layer& merged,
                       const CompositeOptions& options);

} // namespace bw
