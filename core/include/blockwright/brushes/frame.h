#pragma once
// The Frame tool's drawing (#345): a frame style drawn to fit the rectangle
// a drag makes. The editor's tool and `replay`'s frame step both draw it
// here, so a step gives the cells the tool gives.

#include "blockwright/brush.h"
#include "blockwright/edit.h"
#include "blockwright/frame.h"

#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace bw {

// The cells a drag from (fromX, fromY) to (toX, toY) draws `style` in: the
// cells between them, grown to the style's minimum away from the press.
CellRect frameRect(const FrameStyle& style, int fromX, int fromY, int toX, int toY);

// The edit a drag of the Frame tool lands: `style` drawn in the rectangle
// the drag makes (recoloured to `pen` when `penColours`), or with `erase`
// (the right button) `blank` written over the cells it would cover. A cell
// the style says keeps the background takes the one already where it lands:
// the layer's own, or over a transparent cell what `below` gives (the cell
// the layers below show there), never one from a layer above. On a pixel
// layer that is the pixel the glyph leaves (a ▀'s bottom, a ▄'s top).
// Nothing for a style that draws no cell at that size.
CellEdit frameEdit(const Canvas& canvas, const StrokeOptions& options, const FrameStyle& style, bool penColours,
                   const Pen& pen, int fromX, int fromY, int toX, int toY, bool erase, const Cell& blank,
                   const std::function<Cell(int, int)>& below);

// The first glyph `style` draws that a pixels layer cannot hold under
// `symmetry` on a canvas `width` x `height`, with the glyphs it is written
// as: the glyph itself first when the layer cannot hold it, else the glyphs
// radial symmetry turns it into (a ▄ on its side). Every glyph the style can
// draw counts: corners, edges and, when it has one, the fill. Nothing when
// the layer holds them all.
std::optional<std::pair<char32_t, std::vector<char32_t>>> frameUnheldGlyph(const FrameStyle& style,
                                                                          const Symmetry& symmetry, int width,
                                                                          int height);

} // namespace bw
