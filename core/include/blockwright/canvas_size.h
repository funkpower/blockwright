#pragma once
// Canvas Size (PLAN §5, #397): the canvas made another size, the old canvas
// placed in the new one by an anchor. Crop to Selection (#609) and Trim
// (#610) are this with a shift they work out themselves.
#include "blockwright/layer.h"
#include "blockwright/sauce.h"
#include "blockwright/selection.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace bw {

// Where the old canvas sits in the new one: a corner, the middle of a side
// or the centre. Row by row, top-left first.
enum class Anchor : std::uint8_t { TopLeft, Top, TopRight, Left, Centre, Right, BottomLeft, Bottom, BottomRight };

// "top-left", "top", ... "bottom-right" ("centre" for the middle), and back;
// empty for any other name.
std::string_view anchorName(Anchor anchor);
std::optional<Anchor> anchorFromName(std::string_view name);

// Where the old canvas's top-left cell lands on the new canvas, in cells:
// 0 at a left (top) anchor, the whole change at a right (bottom) one, and
// at the centre half of it, rounded toward 0, so the odd column goes on the
// right (the odd row at the bottom) whether the canvas grows or shrinks,
// and growing by n and shrinking by n at the centre give the old place back.
struct CellShift {
    int dx = 0, dy = 0;
    bool operator==(const CellShift&) const = default;
};
CellShift anchorShift(int oldWidth, int oldHeight, int width, int height, Anchor anchor);

// Why `stack` can't take a canvas of width by height, or empty when it can:
// a canvas is 1 to kMaxColumns wide and 1 to kMaxRows high (ansi.h, as
// File > New and the readers hold it), and the layers it leaves may hold no
// more cells together than a project holds (project::kMaxTotalCells).
std::optional<std::string> canvasSizeProblem(const LayerStack& stack, int width, int height);

// `stack` on a canvas of width by height, the old canvas's top-left at
// `shift` on it. A layer that covers the old canvas exactly (at (0, 0), the
// canvas's size) and is a cells or pixels layer follows the canvas: it is
// made the new canvas's size at (0, 0), its cells moved by `shift`, the
// cells it gains its blank cell (Cell{} on the bottom cells layer, the
// blank Document::blankCell gives there; transparentCell() on any other)
// and those past the new edges dropped. A pair cut there keeps the half on
// the canvas as a space in that half's colours (PLAN §16). Every other
// layer (smaller, moved or larger, and every text, generator and reference
// layer) keeps all its cells and moves by `shift`; a reference picture by
// `shift` in canvas pixels on the 8 px base the picture is stored in, a cell
// being 8 by 16 at either letter spacing (`cellWidth` is not used), clamped to ReferenceImage::kMaxPlace. Ids, order,
// the next id and every other property stay as they are. `shift` may put
// the old canvas anywhere; nothing here checks the size (canvasSizeProblem).
LayerStack resizeCanvas(const LayerStack& stack, int width, int height, CellShift shift, int cellWidth);

// The cell width, in canvas pixels, resizeCanvas moves a reference picture
// by for a document with `sauce`: 9 with SAUCE's 9 px letter spacing, 8
// otherwise (render's glyphWidth with no font width of its own).
int canvasCellWidth(const std::optional<Sauce>& sauce);

// The selection after the resize: its bounds moved by `shift` and cut to
// the width by height canvas, or none if nothing of it is left.
// Document::resizeCanvas (Format > Canvas Size...) and the replay's
// canvasSize step (PLAN §9) both take it from here.
Selection resizedSelection(const Selection& selection, CellShift shift, int width, int height);

// Crop (#609): the canvas made `rect`, a rectangle of the old canvas in
// cells. It is resizeCanvas at rect's size with the old canvas's top-left
// at (-rect.x, -rect.y), so layers follow the rules above. Crop to Selection
// and Trim both call it.
CellShift cropShift(const CellRect& rect);
LayerStack cropCanvas(const LayerStack& stack, const CellRect& rect, int cellWidth);

// The part of `selection` that lies on a width by height canvas: what Crop
// to Selection makes the canvas. Empty when nothing is selected or none of
// it is on the canvas.
CellRect cropRect(const Selection& selection, int width, int height);

// Trim (#610): the smallest rectangle of `composite` holding every cell that
// isn't blank (irc::isEdgeBlank, the lint's blank-edge-rows rule), so cropping
// to it removes the blank rows and columns at all four edges. Empty when
// every cell is blank: an all-blank canvas has nothing to keep, and Trim
// leaves it as it is.
std::optional<CellRect> trimBounds(const Canvas& composite);

} // namespace bw
