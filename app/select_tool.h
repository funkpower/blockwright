#pragma once
// The selection tool (PLAN §4). Drag to select a rectangle; drag inside it,
// or press an arrow key, to lift the cells into a floating selection and
// move them. A paste floats too. A floating selection is only drawn until
// Enter or a click stamps it onto the canvas as one edit, in the paste mode;
// Esc puts it back. Delete clears the selection. Flips and rotations work on
// the floating cells, or on the selection in place as one edit.
//
// A float with slice insets (a resizable Library stamp, stamp_slice.h) shows
// handles on its outline: dragging one re-cuts the stamp to the new size,
// the opposite side staying put. A frame has eight, a band the two on its
// ends. Each re-cut starts from the stamp as saved, so shrinking and growing
// back loses nothing; only the stamp at the end is an edit.
//
// The selection itself is the view's (CanvasView::selection), so it outlives
// the tool. A floating selection doesn't: switching tools, typing or saving
// stamps it, and undo, redo or a new canvas drops it (cancel).
//
// A float the active layer can't hold (▌ ▐ on a pixel layer, which a
// quarter turn makes ▀ ▄) floats and shows as it is, but doesn't land: each
// stamp of it is refused with the reason in the status bar, and the float
// stays where it is until it is turned or dropped (PLAN §12).
//
// The clipboard is the tool's own: cells with their colours. Copy and Cut
// also put the cells on the system clipboard as text: the glyphs as plain
// text, IRC text (clip::kIrcMime) and a UTF-8 .ans (clip::kAnsiMime), with a
// mark naming the copy (clip::kCopyMime). Paste floats the tool's own cells while the system
// clipboard still holds that copy, or holds no text; any other text it reads
// into cells (clip::readText) and floats those (PLAN §4, System clipboard).

#include "tool.h"

#include "blockwright/selection.h"
#include "blockwright/stamp_slice.h"

#include <QByteArray>
#include <QMetaObject>

#include <array>
#include <optional>
#include <vector>

namespace bw {

class SelectTool : public Tool {
    Q_OBJECT
public:
    explicit SelectTool(QObject* parent = nullptr);

    // The view's selection (empty before the tool was first active).
    const Selection& selection() const;
    // Selects `rect`, clipped to the canvas; stamps a floating selection
    // first. Needs the tool to be active.
    void select(const CellRect& rect);
    void selectAll();
    void deselect();

    bool floating() const { return floating_; }
    const CellBlock& floatingBlock() const { return float_; }
    QPoint floatingPos() const { return floatPos_; }

    const CellBlock& clipboard() const { return clipboard_; }
    // Whether Paste has something to float: the tool's own cells, or text on
    // the system clipboard.
    bool canPaste() const { return !clipboard_.empty() || systemText_; }
    // The Selection > Paste Mode setting.
    PasteMode pasteMode() const { return mode_; }
    // The mode the floating selection stamps in: its own (floatBlock), or
    // the setting.
    PasteMode effectivePasteMode() const { return floating_ && floatMode_ ? *floatMode_ : mode_; }
    // Sets the setting. During a float with a mode of its own, this
    // overrides that mode too, and the pick stays the setting.
    void setPasteMode(PasteMode mode);

    // The Edit and Selection menu actions. Each that changes the canvas is
    // one undo step; with nothing selected they do nothing. On a layer
    // that takes no edit, Cut, Delete and the flips and turns of selected
    // cells change nothing (Cut copies nothing) and the status bar says why.
    void copy();
    void cut();
    // Floats the clipboard at the cell cursor: the system clipboard's text
    // as cells, unless it holds this tool's last copy or no text.
    void paste();
    // Floats `block` with its top-left at `cell`, as paste floats the
    // clipboard (a Library stamp). Stamps a floating selection first. With
    // `mode`, this float stamps in that mode instead of the setting, which
    // stays as it was; the mode ends when the float lands or is dropped.
    // With `slice` (one sliceProblem passes), the float is resizable.
    // `name` names it in a refused landing's message (a stamp's file).
    // False, and nothing floated, when a float before it can't land.
    bool floatBlock(const CellBlock& block, QPoint cell, std::optional<PasteMode> mode = std::nullopt,
                    const std::optional<StampSlice>& slice = std::nullopt, const QString& name = {});
    // Whether the floating selection is resizable, and its slice as it
    // stands (flips and rotations turn it with the cells).
    bool resizable() const { return floating_ && resizable_.has_value(); }
    std::optional<StampSlice> floatingSlice() const {
        return resizable() ? std::optional<StampSlice>(resizable_->slice) : std::nullopt;
    }
    // The flips and rotations a re-cut of the float replays, and the bytes
    // held to put a Resize drag back (the float as the drag took it), for
    // the tests: none once the drag ends.
    std::size_t floatTurns() const { return resizable() ? resizable_->turns.size() : 0; }
    std::size_t resizeRollbackBytes() const {
        std::size_t n = resizeOld_.cells.capacity() * sizeof(Cell);
        if (resizeOldSlice_)
            n += (resizeOldSlice_->saved.cells.capacity() + resizeOldSlice_->source.cells.capacity()) * sizeof(Cell) +
                 resizeOldSlice_->turns.capacity() * sizeof(Transform);
        return n;
    }
    // Re-cuts a resizable float to `rect`, in canvas cells; whether it could
    // (a size under the minimum or over the maximum can't).
    bool resizeFloat(const QRect& rect);
    // The handle under `pos`, in view pixels, or -1: 0 is the top-left
    // corner, then clockwise to 7, the left edge's middle.
    int handleAt(QPoint pos) const;
    static constexpr int kHandle = 8;
    // Delete: clears the selected cells, or drops a floating selection
    // (clearing the cells it was lifted from).
    void clear();
    // Flips or turns the floating selection, or the selected cells as one
    // edit. A turn of selected cells that would put some past the canvas edge
    // is refused, with a status notice; a float may hang off the edge.
    void transform(Transform t);
    // Moves the floating selection, lifting the selected cells first.
    void moveBy(int dx, int dy);
    // Writes the floating selection onto the canvas. False, the float
    // still floating and nothing written, when the active layer can't hold
    // it (Document::unheldGlyphs): the status bar says why. True otherwise,
    // and with nothing floating.
    bool stamp();
    // Why the floating selection can't land, as its last stamp found:
    // "a Pixels layer holds no ▌"; empty when it may, or nothing floats.
    QString unlanded() const override { return floating_ ? refusal_ : QString(); }

    void activate(CanvasView* view) override;
    void deactivate() override;
    // Esc: ends a drag and drops a floating selection, which puts lifted
    // cells back where they were (the lift never edited the canvas).
    void cancel() override;
    // Focus lost mid-drag: a dragged floating selection goes back to where
    // the drag picked it up and stays floating; a new rectangle just ends.
    void cancelDrag() override;
    void finish() override { stamp(); }
    // A switch to another tool lands the float first; refused when it can't.
    bool release() override { return stamp(); }
    bool dragging() const override { return drag_ != Drag::None; }
    bool mousePress(const ToolEvent& e) override;
    bool mouseMove(const ToolEvent& e) override;
    bool mouseRelease(const ToolEvent& e) override;
    bool keyPress(QKeyEvent* e) override;
    void paintCells(QPainter& p, const QRect& exposed) const override;
    const CellEdit& layerCells() const override;
    void paint(QPainter& p) const override;
    bool drawsSelection() const override { return floating_; }
    // What stamping the floating selection would write.
    const CellEdit& pending() const override;

private:
    // Whether a cut or clear would edit a layer that takes no edit; it then
    // says why.
    bool clearRefused();
    enum class Drag { None, Select, Pending, Float, Resize };
    struct Resizable {
        CellBlock saved;  // the stamp as saved
        StampSlice savedSlice;
        std::vector<Transform> turns;  // the float's flips and rotations, in order
        CellBlock source;  // `saved` with `turns` applied, and its slice
        StampSlice slice;
    };
    // The handles' centres, in view pixels, in handleAt's order; a handle
    // the slice has no use for is unset.
    std::array<std::optional<QPoint>, 8> handles() const;

    const Canvas& canvas() const;
    // The cells of `sel` on the active layer, marked as a pixel layer's
    // when it is one (CellBlock::pixelLayer).
    CellBlock copied(const Selection& sel) const;
    // Lifts the selected cells into a floating selection.
    void lift();
    void setFloatPos(QPoint pos);
    void setSelection(const Selection& s);
    // Lets go of what a Resize drag holds to put the float back, once the
    // drag has ended.
    void dropResizeRollback();
    // A Resize drag's dragged side to the cell edge nearest `px`.
    void resizeToward(QPoint px);
    // Why `edit`, a stamp of the float, can't land on the active layer
    // (Document::unheldGlyphs), or nothing; `turnable`, when given, is set
    // to whether a quarter turn of the float would let it.
    QString landingProblem(const CellEdit& edit, bool* turnable = nullptr) const;
    // The edit as the landing check reads it: every ▌ ▐ the float holds
    // added at its place as the glyph it is, whether or not the paste writes
    // it (a transparent ▌ ▐ is a half pixel on its side, which holds no
    // pixel and which stampBlock leaves out; Under mode skips a cell over
    // one that isn't blank), so a float that holds one is refused rather
    // than landing as an erase of what it was lifted from.
    CellEdit withSideways(const CellEdit& edit) const;
    // What stamping would write, as a 1x picture of the cells it changes.
    void updatePreview() const;

    CanvasView* home_ = nullptr;  // the view the tool was last active in
    bool floating_ = false;
    CellBlock float_;
    QPoint floatPos_;
    bool lifted_ = false;
    Selection liftedFrom_;
    CellBlock clipboard_;
    // Puts `block` on the system clipboard as text, marked with a new
    // copyMark_.
    void toSystemClipboard(const CellBlock& block);
    // The system clipboard's text as cells (empty for a blank text), or
    // nothing when it holds this tool's last copy (copyMark_) or no text.
    std::optional<CellBlock> fromSystemClipboard(std::vector<std::string>* cuts = nullptr) const;
    QByteArray copyMark_;      // the mark of this tool's last copy
    bool systemText_ = false;  // the system clipboard holds text
    PasteMode mode_ = PasteMode::Normal;
    std::optional<PasteMode> floatMode_;  // this float's own mode
    std::optional<Resizable> resizable_;  // this float's own slice
    QString floatName_;                   // floatBlock's name for it
    QString refusal_;  // why the last stamp of this float was refused, until it changes

    Drag drag_ = Drag::None;
    QPoint dragStart_, dragOffset_;
    QPoint dragFrom_;  // where the floating selection was when the drag took it
    bool dragMoved_ = false;
    int handle_ = -1;  // the handle a Resize drag holds
    // The float when a Resize drag took it, for cancelDrag: its cells, place
    // and slice, so a turn or nudge made during the drag goes back too.
    CellBlock resizeOld_;
    QPoint resizeOldPos_;
    std::optional<Resizable> resizeOldSlice_;

    mutable bool previewStale_ = true;
    mutable CellEdit pending_;
    mutable EditPreview preview_;

    QList<QMetaObject::Connection> connections_;
};

} // namespace bw
