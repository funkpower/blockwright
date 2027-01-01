#pragma once
// The editing view: the canvas at an integer zoom with a cell cursor.
// Arrow keys, Home/End and Enter move the cursor; printable keys and
// input-method commits write the glyph in the pen's colours; F1-F10 write
// the glyphs of the current glyph set; Backspace and Delete clear. Every
// edit is one command on the document's undo stack.
//
// Alt+left-drag moves the active layer. A tool (tool.h) sees other mouse
// and key events first; what it doesn't take
// falls through to the keyboard behaviour above. The view holds the
// selection, which every tool reads. Over the canvas it draws, in order, the
// tool's cells in progress, the reference layers, the screen-size guides, the
// selection's outline and the tool's marks; none of them is part of the
// document. Each reference layer is drawn under the visible art layers above
// it in the stack, the tool's cells in progress among them.
//
// The view and the preview draw in view pixels (device_grid.h): logical
// pixels at a whole device pixel ratio, whole device pixels at a fractional
// one, so every canvas pixel is a whole block of device pixels.

#include "blockwright/brush.h"
#include "blockwright/brushes/detail.h"
#include "blockwright/brushes/form.h"
#include "blockwright/brushes/texture.h"
#include "blockwright/canvas_renderer.h"
#include "blockwright/edit.h"
#include "blockwright/halfblock.h"
#include "blockwright/layer.h"
#include "blockwright/ramp.h"
#include "blockwright/selection.h"

#include <QElapsedTimer>
#include <QImage>
#include <QWidget>
#include <QtGlobal>

#include <functional>
#include <optional>

namespace bw {

class Document;
class Tool;

class CanvasView : public QWidget {
    Q_OBJECT
public:
    static constexpr int kMinZoom = 1, kMaxZoom = kMaxScale;

    CanvasView(Document* doc, CanvasRenderer* renderer, QWidget* parent = nullptr);

    int zoom() const { return zoom_; }
    // Clamped to kMinZoom-kMaxZoom, and remembered for the next run. Without
    // an anchor the view's centre cell stays at the centre and a cell cursor
    // that was in view stays in view (#723); with one (a point in the scroll
    // area's viewport) the canvas point under it stays under it, and the cursor
    // is left where it falls (the Ctrl+wheel zoom).
    void setZoom(int zoom, std::optional<QPoint> anchor = std::nullopt);
    // A wheel event with the pointer at `anchor` in the scroll area's
    // viewport: Ctrl+wheel zooms around it and is accepted, anything else is
    // ignored. Ctrl+wheel works over the whole viewport, margin included.
    void zoomWheel(QWheelEvent* e, std::optional<QPoint> anchor);
    // Whether a middle drag is panning the view in its scroll area (mousePressEvent).
    bool panning() const { return pan_.has_value(); }

    Cursor cellCursor() const { return cursor_; }
    void setCellCursor(Cursor c);  // kept on the canvas

    // The pen, its colours kept in the settings between runs (pen/foreground
    // and pen/background); its formatting starts off each run.
    const Pen& pen() const { return pen_; }
    void setPen(const Pen& pen);
    // The pen's colours one at a time, as swatches 0-98 (swatchColor): 0-15
    // the palette's indices, 16-98 mIRC's colours as their exact RGB.
    void setForeground(int index);
    void setBackground(int index);

    // What the brush tools paint with, like the pen: the brush settings
    // (size, tip, strength, what a stylus's pressure scales), the ramp the
    // ramp brushes walk, and the alpha lock, which leaves transparent cells
    // alone: the active layer's (PLAN §5), so setting it is an undo step on
    // the document and it follows the active layer. A change redoes a drag
    // in progress, so what it shows stays what it lands.
    const BrushSettings& brushSettings() const { return brush_; }
    // Size and strength clamped. The light direction is the document's
    // (Document::setLight, #545): setting it here sets that, and a project
    // opening with its own light sets it here.
    void setBrushSettings(const BrushSettings& settings);
    const Ramp& ramp() const { return ramp_; }
    void setRamp(const Ramp& ramp);  // ignored if rampProblem finds one
    bool lockTransparent() const;
    void setLockTransparent(bool on);
    // Sample merged (PLAN §5): the eyedropper picks, and fill floods by,
    // what the canvas shows (the composite) instead of the active layer.
    bool sampleMerged() const { return sampleMerged_; }
    void setSampleMerged(bool on);
    // The form brush's shape, rim light and glint (its light is the brush
    // settings' lightDirection), and the soft brush's hardness (0-1).
    const FormOptions& formOptions() const { return form_; }
    void setFormOptions(const FormOptions& options);
    double hardness() const { return hardness_; }
    void setHardness(double hardness);  // clamped
    // What the outline brush takes as the shape: the ramp's cells, or those
    // in the selection (a seam beside another shape takes the line).
    OutlineShape outlineShape() const { return outlineShape_; }
    void setOutlineShape(OutlineShape shape);
    // The texture stamp's kind, density and seed (brushes/texture.h), kept
    // in the settings between runs.
    const TextureOptions& textureOptions() const { return texture_; }
    void setTextureOptions(const TextureOptions& options);  // density, seed and lengths clamped

    // The F-key glyph set (glyph_sets.h), wrapping round at either end of
    // the sets the typing policy offers; kept in the settings between runs
    // (glyphSet/index, 0-20). A kept Unicode set (16-20) under the CP437
    // policy reads as the default set, and comes back under Unicode.
    int glyphSet() const;
    void setGlyphSet(int set);
    // What typing and the F-key sets offer: the document's typingPolicy, by
    // its target and .ans encoding (#350 slice 2).
    TypingPolicy typingPolicy() const;

    // The cursor's cell in view pixels: the canvas at this zoom is
    // viewSize() of them, and tools paint in them.
    QRect cellRect(Cursor c) const;
    // The cursor's frame in view pixels: its cell, or the two of a wide
    // glyph when it is on the lead or the continuation (PLAN §16, Rendering).
    QRect cursorRect() const;
    // Whether the cursor's frame is drawn (on until turned off): the
    // window's screenshots (#295) leave it out.
    bool cursorShown() const { return cursorShown_; }
    void setCursorShown(bool on);
    // Cell `cell` in view pixels, and the cell under a view pixel (rounded
    // down, so it may be off the canvas).
    QRect cellRect(const QPoint& cell) const { return cellRect(Cursor{cell.x(), cell.y()}); }
    QPoint cellAt(const QPoint& pixel) const;
    // The half-block pixel row under a view pixel: two to a cell row,
    // rounded down.
    int halfRowAt(const QPoint& pixel) const;
    QSize viewSize() const;
    // The widget (logical) pixels a view rect covers, and the view pixel
    // under a widget point.
    QRect toWidget(const QRect& view) const;
    QPoint toView(const QPointF& widget) const;

    // Where an Alt+drag's preview shows art layer `id` (its offset, which
    // the document gets only when the drag lands); unset while no drag
    // moves it. layerShown(id) tells when that moves the letters.
    std::optional<QPoint> shownOffset(LayerId id) const;
    // Ends a drag the tool has going, if any, without an edit, a pan, and
    // an Alt+drag's preview.
    void cancelDrag();

    Document* document() const { return doc_; }
    CanvasRenderer* renderer() const { return renderer_; }

    // The tool that sees events first; null for keyboard mode only.
    Tool* tool() const { return tool_; }
    void setTool(Tool* tool);

    // Pushes `edit` as one undo command, through mirror mode unless it is
    // `mirrored` already (a drawing tool mirrors what it draws); the cursor
    // stays. False if it changed nothing. Any other change to the document
    // (undo, redo, an edit made elsewhere, a new canvas) cancels the tool,
    // and undo, redo or a format change ends a drag the tool has going.
    bool applyEdit(const CellEdit& edit, bool mirrored = false);
    // Runs `change`, a change the tool makes to the document other than a
    // cell edit (a text layer's source), as the view's own: like an edit
    // through applyEdit, it doesn't cancel the tool. A change of active
    // layer still does.
    void ownChange(const std::function<void()>& change);
    // `edit` as mirror mode would push it: mirrored when it is on.
    // `unmirrored`, when given, is set to the number of wide pairs that got
    // no mirrored copy, over their own image on the centre column
    // (mirrorEdit); applyEdit says so in the status bar.
    CellEdit mirrored(const CellEdit& edit, int* unmirrored = nullptr) const;
    // Puts a notice in the status bar (statusNotice): what an edit or a
    // transform couldn't do.
    void notify(const QString& text) { emit statusNotice(text); }
    // Whether the active layer takes an edit now (Document::editable) and,
    // when `edit` is given, the glyphs it writes (Document::unheldGlyphs).
    // When it doesn't, the status bar says why, Document::editProblem's
    // reason as a sentence ("The layer is locked"), and false is returned.
    // Every refused edit says so through it: typing, a drawing tool's
    // press, applyEdit, and the selection and Edit commands.
    bool takesEdit(const CellEdit& edit = {});
    // `glyphs` as text, for a message; "a wide character" for a wide pair's
    // second half alone.
    // One glyph, whole (a cluster keeps its marks), in curly quotes.
    static QString quotedGlyph(Glyph g);
    static QString glyphsText(const std::vector<Glyph>& glyphs);
    // The tool writes what it has in progress (a floating selection) as an
    // edit: before the view's own edits, and before the document is saved
    // or checked for unsaved changes. Returns why it couldn't (a floating
    // selection the active layer can't hold, Tool::unlanded), which leaves
    // it as it was, or nothing; the caller then doesn't go on.
    QString finishTool();

    // The selected cells, clipped to the canvas; empty for none. It stays
    // across tool switches and is cleared by a new canvas.
    const Selection& selection() const { return selection_; }
    // Whether the pointer is drawing or moving something.
    bool inDrag() const { return dragging(); }
    void setSelection(const Selection& selection);
    // Draws the outline of cells `r` as the selection's (dashed) or a
    // floating selection's (dotted) marquee.
    void paintOutline(QPainter& p, const CellRect& r, bool floating) const;

    // Mirror mode: every edit is repeated at the mirrored column with its
    // glyphs flipped (mirrorEdit).
    bool mirror() const { return mirror_; }
    void setMirror(bool on);
    // The symmetry the drawing tools repeat what they paint with (PLAN
    // §10): the chosen mode while mirror mode is on, none while it is off.
    // Mirror X is chosen at first. Setting a mode turns mirror mode on,
    // setting None turns it off and keeps the mode chosen before. Edits
    // made outside the drawing tools (typing, paste, delete) are mirrored
    // in mirror X only (mirrored()).
    Symmetry symmetry() const;
    const Symmetry& symmetryChoice() const { return symmetry_; }
    void setSymmetry(const Symmetry& symmetry);  // folds clamped to 2-8
    // Pulls a set radial centre onto the canvas (on Document::reset).
    void fitSymmetryCentre();
    // How the half-block pencil joins its points: 4-connected by default.
    Connectivity pencilConnectivity() const { return pencil_; }
    void setPencilConnectivity(Connectivity c);

    // Screen-size guides: a line after column `size.width()` and one after
    // every `size.height()` rows. An empty size shows none.
    QSize guide() const { return guide_; }
    void setGuide(const QSize& size);

    // The visible reference layers (layer.h), bottom first, each drawn at
    // its own place, size and opacity in its place in the stack: over the
    // art under it, and under the halves of cells the visible art layers
    // above it cover (coverageAbove). A canvas pixel is `zoom` view pixels.
    //
    // Each is drawn from a copy of its whole picture scaled to the view
    // size it shows at (averaged when reduced, interpolated when enlarged),
    // the copies of all the visible ones at most kMaxReferencePixels
    // together (shared evenly, drawn scaled up past that). Made on paint.
    QSize referenceCacheSize(LayerId id) const;
    static constexpr qint64 kMaxReferencePixels = qint64(1) << 24;
    // The decoded pictures the copies are made from: one a picture however
    // many visible layers show it, each read at most kMaxReferencePixels
    // (scaled on read past that). Only the visible layers' are kept.
    int referencePictureCount() const { return int(pictures_.size()); }
    QSize referencePictureSize(LayerId id) const;
    // Keeps `image` as the decoded picture of `bytes`, as Open Reference
    // Image has just read it, so the first paint doesn't decode it again.
    void keepReferencePicture(const std::shared_ptr<const std::string>& bytes, QImage image);
    // The size, in canvas pixels, the canvas is: its columns and rows in
    // cells of this glyph width.
    QSize canvasPixels() const { return renderer_->imageSize(); }

    // The active reference layer's place, in view pixels, as the canvas
    // shows it (a move or resize in progress included); unset when the
    // active layer isn't a visible reference layer.
    std::optional<QRect> referenceFrame() const;
    // A corner handle of the frame, kHandle view pixels square and centred
    // on its corner: the one under view point `p` (0 top-left, 1 top-right,
    // 2 bottom-right, 3 bottom-left), or -1. A left drag on one with the
    // Move/Transform tool resizes the layer, its aspect kept unless Shift
    // is held; a drag anywhere else moves it, by canvas pixels.
    static constexpr int kHandle = 8;
    int referenceHandleAt(QPoint p) const;

    QSize sizeHint() const override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

    // Call after the document was replaced: resizes and repaints.
    void canvasReset();
    // Repaints these cells (cell coordinates).
    void cellsChanged(const QRegion& cells);

signals:
    void cursorMoved(bw::Cursor cursor);
    // The text cursor the tool draws (Tool::drawnCaret) moved to these
    // cells, or one appeared there; not while an Alt+drag moves a layer.
    void caretMoved(const QRect& cells);
    void zoomChanged(int zoom);
    void penChanged(const bw::Pen& pen);
    // The current set, or the sets the typing policy offers, changed (a set
    // picked, or the document's target or encoding changed or a new one
    // opened).
    void glyphSetChanged(int set);
    // The characters of typed or committed text that isTypeable refuses
    // under the typing policy (under CP437 no CP437 code, or a byte .ans
    // reads as a control code; under Unicode a control a UTF-8 .ans can't
    // hold, or a cluster past 16 code points); the text was not written.
    // rejectedGlyphsMessage says why.
    void glyphRejected(const QString& text);
    // A notice for the status bar: what an edit or a transform couldn't do
    // (a wide pair mirror mode can't copy, a rotation refused).
    void statusNotice(const QString& text);
    void mirrorChanged(bool on);
    // The symmetry or the pencil's connectivity changed (and mirror mode
    // with it, if it did).
    void symmetryChanged();
    // A reference layer's picture could not be decoded or scaled for this
    // zoom; it is not drawn (or tried again) until the zoom, its size or its
    // picture changes.
    void referenceFailed();
    void selectionChanged();
    // setTool switched to another tool.
    void toolChanged();
    // The brush settings, the ramp or the alpha lock changed.
    void brushChanged();
    // Offset feedback for the canvas's Alt+drag, or why it was refused.
    void layerMoveStatus(const QString& text);
    // Layer `id` shows somewhere else with no command telling: an Alt+drag's
    // preview moved it, or the drag ended away from where it landed.
    void layerShown(LayerId id);

protected:
    bool event(QEvent* e) override;
    // Installed on the window while a stylus stroke goes on through a menu
    // opened from the keyboard.
    bool eventFilter(QObject* watched, QEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void keyReleaseEvent(QKeyEvent* e) override;
    void inputMethodEvent(QInputMethodEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    // A stylus drives the tool as the mouse does, with its pressure in the
    // ToolEvent; what the tool doesn't take is left for the mouse event Qt
    // makes from it.
    void tabletEvent(QTabletEvent* e) override;
    void focusOutEvent(QFocusEvent* e) override;

private:
    // Every edit the view makes goes through here: it is pushed on the
    // document's undo stack as one command, and the cursor moves on.
    void commit(const EditResult& r);
    // Says in the status bar that `pairs` wide pairs got no mirrored copy.
    void noteUnmirrored(int pairs);
    // Writes the printable characters of `text` over the replacement range
    // (relative to the cursor) as one edit. If isTypeable refuses any of them
    // under the typing policy nothing is written and they are reported
    // instead.
    void typeText(const QString& text, int replaceStart = 0, int replaceLength = 0);
    void updateSize();
    // The device pixel ratio changed: view pixels changed size.
    void dprChanged();
    void paintOverlays(QPainter& p, const QRect& clip);
    // The visible reference layers (layer.h), bottom first, each at its own
    // place, size and opacity, under the art above it.
    void paintReferenceLayers(QPainter& p, const QRect& clip);
    // The part of `view` (view pixels) a reference layer at `index` shows
    // through: what the visible art layers above it don't cover
    // (coverageAbove), by half cells, an art layer being moved where the
    // drag has it and the active layer's cells as the tool's cells in
    // progress leave them (Tool::layerCells).
    QRegion uncoveredBy(std::size_t index, const QRect& view) const;
    const QImage& referencePicture(const ReferenceImage& picture);
    // The document changed under the tool: it drops what it has in progress.
    void cancelTool();
    bool dragging() const;
    // A layer move from view point `p`: an art layer moves by whole cells,
    // a reference layer by canvas pixels, or is resized from the corner
    // handle under `p` when the tool movesLayer.
    void beginLayerMove(QPoint p);
    void moveLayerTo(QPoint p, Qt::KeyboardModifiers modifiers);
    void endLayerMove(bool commit);
    // Shift going down or up during a layer move: a reference layer's
    // resize redrawn at once. True if the move takes the key.
    bool layerMoveModifier(QKeyEvent* e);
    // The canvas pixel under view point `p`.
    QPoint canvasPixelAt(QPoint p) const;
    void brushSettingsChanged();

    Document* doc_;
    CanvasRenderer* renderer_;
    int zoom_ = kMinZoom;
    int wheelAccum_ = 0;  // wheel delta not yet worth a zoom step
    QElapsedTimer wheelClock_;  // since the last Ctrl+wheel event
    static constexpr int kWheelPauseMs = 500;
    Cursor cursor_;
    bool cursorShown_ = true;
    Pen pen_;
    int glyphSet_;
    Tool* tool_ = nullptr;  // owned by the tool registry
    std::optional<QRect> caret_;  // the tool's drawn text cursor (cells)
    bool ownEdit_ = false;  // the view is pushing an edit
    struct LayerMove {
        std::uint64_t id;  // 0: consume a refused gesture without a tool edit
        QPoint press, origin, shown;  // cells; canvas pixels for a reference
        QSize size;
        // A reference layer's picture, in canvas pixels: where it was and
        // where the drag shows it, and the corner handle being dragged (-1
        // for a move). The view draws it there; the document has it only
        // once the drag lands.
        bool reference = false;
        QRect from{}, frame{};
        int corner = -1;
        QPoint at{};  // the pointer's last view point
    };
    std::optional<LayerMove> layerMove_;
    // A middle drag pans the scroll area the view is in, keeping the point
    // grabbed under the pointer (#149). It is no tool's and makes no edit,
    // so it starts only with no other button held and no drag going on.
    // It is a drag of the device that pressed it (setDrag, dragging()), so
    // other presses, the other device's and a pen's included, wait for it
    // to end; the undo key or a lost focus ends it where it is (cancelDrag).
    struct Pan {
        QPointF start;  // global
        QPoint scroll;  // the scroll bars' values at the start
    };
    std::optional<Pan> pan_;
    void panTo(QPointF global);
    void endPan();
    // The device whose press started the tool's drag: it owns the drag, and
    // the other device's events are ignored while the drag goes on. The
    // ownership ends with the drag, however it ends (a release, Esc, a lost
    // focus), whatever buttons are still held. A stylus's events
    // reach the view as tablet events, or as the mouse events Qt makes of
    // the ones the view doesn't accept.
    enum class Pointer { None, Mouse, Stylus, StylusMouse };
    Pointer drag_ = Pointer::None;
    static Pointer pointerOf(const QMouseEvent* e);
    // Sets the drag's owner; while the owner is one whose mouse events drive
    // the drag and the view is shown, the view filters the application's
    // events and drops another device's mouse events (filtering_).
    void setDrag(Pointer p);
    bool filtering_ = false;
    // Clears the owner of a drag that has ended, and stops its filter;
    // runs on every Tool::changed.
    void syncDrag();
    // Has the input method ask again where the text goes
    // (inputMethodQuery), if the view has the focus.
    void tellInputMethod();
    // Emits caretMoved when the drawn text cursor is somewhere new, but not
    // while an Alt+drag moves a layer; runs on every Tool::changed.
    void followCaret();
    // Whether the tool's drag is going on and another device than `p` owns
    // it; clears the owner of a drag that has ended.
    bool othersDrag(Pointer p);
    // A press no tool takes, at view point `p`: the cell cursor goes to the
    // cell under it.
    void clickCell(QPoint p);
    // A stylus tablet event, by the view's own record of the pen's buttons
    // (tabletEvent keeps Qt's): returns whether the view took it.
    bool stylusEvent(QTabletEvent* e);
    BrushSettings brush_;
    Ramp ramp_;
    bool sampleMerged_ = false;
    FormOptions form_;
    double hardness_ = 0.0;
    OutlineShape outlineShape_ = OutlineShape::Ramp;
    TextureOptions texture_;
    double stylusPressure_ = 1.0;  // the last press or move's, for its release
    // The stylus's buttons as its last tablet event here held them, and the
    // point the view last saw it at (tabletEvent).
    Qt::MouseButtons stylusButtons_;
    // Qt's own record of the stylus's buttons, as the view last knew it, and
    // whether Qt's tablet grab is the view's.
    Qt::MouseButtons qtStylusButtons_;
    bool stylusGrab_ = false;
    QPoint stylusCell_;
    int stylusHalfRow_ = 0;
    QPoint stylusPos_;  // in view pixels, for a release the view missed
    Selection selection_;
    bool mirror_ = false;
    Symmetry symmetry_{SymmetryMode::MirrorX, 4, std::nullopt};
    Connectivity pencil_ = Connectivity::Four;
    QSize guide_;
    struct Picture {
        std::shared_ptr<const std::string> bytes;
        QImage image;  // null: the bytes would not decode
    };
    std::vector<Picture> pictures_;
    struct Scaled {
        LayerId id;
        std::shared_ptr<const std::string> bytes;
        QSize target;  // the view size the layer shows at
        QSize cache;  // the size `image` was asked to be (it is null if that failed)
        QImage image;
    };
    std::vector<Scaled> scaled_;
};

// The canvas at 1x, for the always-visible preview dock: one view pixel to a
// canvas pixel.
class PreviewWidget : public QWidget {
    Q_OBJECT
public:
    explicit PreviewWidget(CanvasRenderer* renderer, QWidget* parent = nullptr);

    QSize sizeHint() const override;
    void canvasReset();
    void cellsChanged(const QRegion& cells);

protected:
    bool event(QEvent* e) override;
    void paintEvent(QPaintEvent* e) override;

private:
    void updateSize();
    void dprChanged();

    CanvasRenderer* renderer_;
};

} // namespace bw
