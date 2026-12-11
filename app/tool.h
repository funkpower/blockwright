#pragma once
// The canvas view's tools. The view hands its mouse and key events to the
// active tool first, in cell coordinates, except Alt+left-drag, which moves
// the active layer (a plain left drag too, for a tool that movesLayer);
// whatever the tool doesn't take
// goes on to the view's keyboard mode (typing, the cell cursor). A tool edits
// through CanvasView::applyEdit, so each edit is one undo step and mirror
// mode applies to it, and draws what it has in progress (a floating block, a
// marquee) over the canvas. The selection belongs to the view, so it lasts
// across tool switches and every tool can read it. The base class takes
// nothing, so a plain Tool is keyboard mode.
//
// The registry holds the tools and which one is active; the main window
// builds the Tools menu from it and points the view at the active one.

#include "blockwright/edit.h"

#include <QImage>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QRect>
#include <QString>

#include <optional>
#include <vector>

class QKeyEvent;
class QPainter;

namespace bw {

class CanvasView;

// A mouse event in cells. The cell may be off the canvas (a drag past the
// edge); tools clamp what they need. `halfRow` is the half-block pixel row
// under the pointer (halfblock.h): twice the cell row, plus one in a cell's
// bottom half.
struct ToolEvent {
    QPoint cell;
    int halfRow = 0;
    Qt::MouseButton button = Qt::NoButton;  // the button pressed or released
    Qt::MouseButtons buttons;               // the buttons held
    Qt::KeyboardModifiers modifiers;
    double pressure = 1.0;  // a stylus's pressure, 0-1; a mouse gives 1
    QPoint pos;             // the pointer, in view pixels (CanvasView::cellRect's)
};

class Tool : public QObject {
    Q_OBJECT
public:
    Tool(const QString& id, const QString& name, QObject* parent = nullptr);

    QString id() const { return id_; }
    QString name() const { return name_; }
    // The view while the tool is active, else null.
    CanvasView* view() const { return view_; }

    // The view calls these when the tool becomes active or stops being.
    virtual void activate(CanvasView* view);
    virtual void deactivate();

    // Each returns whether the tool took the event.
    virtual bool mousePress(const ToolEvent&) { return false; }
    virtual bool mouseMove(const ToolEvent&) { return false; }
    virtual bool mouseRelease(const ToolEvent&) { return false; }
    virtual bool keyPress(QKeyEvent*) { return false; }
    // Text an input method commits (a dead key, a compose sequence), in
    // place of `replaceLength` UTF-16 units from `replaceStart` units after
    // the text cursor (QInputMethodEvent), and empty for a commit that only
    // deletes; whether the tool took it. Untaken, keyboard mode types it.
    virtual bool inputText(const QString&, int /*replaceStart*/ = 0, int /*replaceLength*/ = 0) { return false; }

    // Whether a drag the tool took is in progress. The undo key during one
    // cancels the drag and undoes nothing; undo, redo or a format change
    // made any other way cancels it too.
    virtual bool dragging() const { return false; }
    // The view's mirror mode or selection changed (or a setting of the
    // tool's own): a drag in progress redoes itself with them, so what it
    // shows stays what it lands.
    virtual void settingsChanged() {}

    // Drops whatever is in progress (a drag, a floating selection) without
    // an edit. The view calls it when the document changes under the tool
    // (undo, redo, an edit the view didn't make, a new canvas).
    virtual void cancel() {}
    // Ends a drag without an edit and undoes what the drag moved; what was
    // there before the drag (a floating selection) stays. The view calls it
    // when it loses focus during a drag the tool took.
    virtual void cancelDrag() {}
    // Writes whatever is in progress onto the canvas as an edit. The view
    // calls it before an edit of its own (typing) and before the document is
    // saved or its unsaved changes are checked.
    virtual void finish() {}
    // Why what is in progress can't be written (finish() left it as it
    // was: a floating selection the active layer can't hold), or nothing.
    virtual QString unlanded() const { return {}; }
    // The registry calls it before another tool becomes active: finishes
    // what is in progress, and whether it could. False keeps this tool
    // active.
    virtual bool release() { return true; }

    // Draws, in view pixels, cells as the canvas will hold them once the
    // tool finishes (a floating selection): over the canvas, under the
    // reference layers and the guides. `exposed` is the part being painted.
    virtual void paintCells(QPainter&, const QRect& /*exposed*/) const {}
    // The active layer's cells paintCells draws changed, in canvas cells,
    // each `after` as the layer composites it (Document::previewEdit's
    // layerCells): the reference layers under the active layer are drawn
    // where they leave them uncovered (coverageAbove). Empty when it draws
    // none or the stack shows no reference layer.
    virtual const CellEdit& layerCells() const;
    // Draws the tool's marks (a marquee) over everything but the cell
    // cursor.
    virtual void paint(QPainter&) const {}
    // Whether paint() draws the selection's outline, so the view doesn't.
    virtual bool drawsSelection() const { return false; }
    // Whether a plain left drag moves the active layer, as Alt+drag does
    // (the Move/Transform tool): the view takes it before the tool.
    virtual bool movesLayer() const { return false; }
    // Whether this press paints the active layer, so a locked layer declines
    // it. A press that only sets something (Clone's Ctrl+click source) says no.
    virtual bool paints(const ToolEvent&) const { return false; }
    // The edit finish() would write, as the document gets it (mirrored, on
    // the active layer); Document::previewEdit makes it the composite cells
    // paintCells draws. Empty when nothing is in progress.
    virtual const CellEdit& pending() const;
    // Where the tool's text cursor is, in view pixels, for an input method
    // (QWidget::inputMethodQuery); unset for the view's cell cursor. The
    // tool emits changed() when it moves.
    virtual std::optional<QRect> caretRect() const { return {}; }
    // The canvas cells of the text cursor paint() draws: the view keeps it
    // in sight when it moves. Unset when none is drawn.
    virtual std::optional<QRect> drawnCaret() const { return {}; }
    // The bar a text cursor is drawn as over `cells`, its cells' view
    // pixels: centred on their left edge, a quarter of a cell wide (2 px at
    // least), with a 1 px rim each side.
    static QRect caretBar(const QRect& cells);
    // A word on the tool's settings for the status bar (the glyph brush's
    // glyph); empty for none.
    virtual QString status() const { return {}; }

signals:
    // The tool's state or overlay changed: the view repaints and the menus
    // update. A drag that ends emits it, after dragging() turns false, so
    // the view stops filtering for the drag.
    void changed();

private:
    QString id_, name_;
    CanvasView* view_ = nullptr;
};

// What a tool's edit in progress will leave, drawn over the canvas: the
// changed cells as the renderer draws them. The edit is shown as given
// (mirror it first for mirror mode, CanvasView::mirrored), and only the
// cells being painted are rendered, so a preview costs what it shows.
class EditPreview {
public:
    void clear();
    bool empty() const { return changes_.empty(); }
    // Keeps what `edit`, built on the active layer, makes of the composite
    // (Document::previewEdit), to draw over the view's canvas, and the
    // active layer's cells it changes (its layerCells).
    void set(const CanvasView& view, const CellEdit& edit);
    // Keeps `edit`'s opaque cells as they are, over the composite, for an
    // edit the active layer can't hold (previewEdit has nothing for it);
    // no layerCells.
    void setUnheld(const CanvasView& view, const CellEdit& edit);
    const CellEdit& layerCells() const { return layerCells_; }
    // Draws it in view pixels, the part within `exposed`.
    void paint(QPainter& p, const CanvasView& view, const QRect& exposed) const;

private:
    // Sorts changes_ row-major, each cell once, and bounds them.
    void settle(const CanvasView& view);

    std::vector<CellChange> changes_;  // on the canvas, row-major
    QRect cells_;                      // their bounding box, in cells
    CellEdit layerCells_;
};

class ToolRegistry : public QObject {
    Q_OBJECT
public:
    explicit ToolRegistry(QObject* parent = nullptr) : QObject(parent) {}

    // Adds a tool and takes ownership of it. The first tool added is active.
    void add(Tool* tool);
    const QList<Tool*>& tools() const { return tools_; }
    Tool* find(const QString& id) const;

    Tool* active() const { return active_; }
    // Makes `tool` active, once the active tool lets go (Tool::release);
    // when it doesn't, activeChanged is emitted for the tool that stays, so
    // what shows the active tool shows it again.
    void setActive(Tool* tool);
    void setActive(const QString& id) { setActive(find(id)); }

signals:
    void activeChanged(bw::Tool* tool);

private:
    QList<Tool*> tools_;
    Tool* active_ = nullptr;
};

} // namespace bw
