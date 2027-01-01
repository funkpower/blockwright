#pragma once
// An open .ans file: the parsed document, its layers, where it lives on
// disk, its undo stack and whether it has unsaved edits. The cells are the
// layer stack's (PLAN §5); canvas() is their composite, what the views draw
// and save() writes, and layerCanvas() the active layer's, what the tools
// edit. Every edit is pushed with edit() as one undo command holding the
// active layer's cell delta; the commands report the canvas cells whose
// composite changed so the views repaint only those. The layer panel's
// changes (add, delete, reorder, rename, visibility, alpha lock) are undo
// commands too; which layer is active is not. The modified flag is the
// stack's clean state: saving marks the stack clean, so undoing back to the
// saved cells clears it.
//
// The file is a flat .ans or a project (PLAN §6), a .bwp zip or a project
// directory; save() writes the first, saveProject() the others. A project
// opens with its layers, iCE and SAUCE fields, and keeps the rest of what
// it holds (ProjectExtras) to save back.

#include "blockwright/ansi.h"
#include "blockwright/canvas_size.h"
#include "blockwright/xbin.h"
#include "blockwright/composite.h"
#include "blockwright/edit.h"
#include "blockwright/generator.h"
#include "blockwright/layer.h"
#include "blockwright/palette_swap.h"
#include "blockwright/project.h"
#include "blockwright/selection.h"
#include "blockwright/text.h"
#include "undo_stack.h"

#include <QObject>
#include <QRegion>
#include <QString>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bw {

class RegularFileError;

// What the SAUCE dialog and the iCE and letter-spacing toggles change: the
// SAUCE record (none until something sets one; writeAnsi then writes a
// fresh one) and whether the canvas uses iCE colours.
struct DocumentFormat {
    std::optional<Sauce> sauce;
    bool ice = true;

    bool operator==(const DocumentFormat&) const = default;
};

// The form of the file behind a document: a flat .ans, or a project as a
// .bwp zip or a directory. Save writes the form it was opened or last saved
// in.
enum class FileForm { Ansi, ProjectZip, ProjectDirectory };

// How Document::read takes a .txt: as IRC text when its bytes look like it
// (Sniff: irc::looksLikeIrcText, and no encoding chosen), as IRC text
// whatever its name or bytes (Irc), or as an .ans (Art).
enum class TxtAs { Sniff, Irc, Art };

// The form a save to `path` writes: a directory that is there is a project
// directory, a name ending in .bwp (any case) a project zip, anything else a
// flat .ans.
FileForm fileFormFor(const QString& path);

// What a project holds besides its art: the IRC budget (the one the row
// meter and Export IRC Text hold lines to, set in View > IRC > Budget...),
// and, kept without showing them, notes.md, the snapshots and the files kept
// byte for byte (refs/, scripts/, thumbnail.png, what a newer minor version
// added), and the TheDraw font files its text layers are set in (the
// project's copies, fonts/…), and the target (Project::target). Opened with
// a project and saved back with it; a flat file has the defaults, a new
// canvas the target it was made with.
struct ProjectExtras {
    project::IrcBudget ircBudget;
    std::string notes;
    std::vector<project::Snapshot> snapshots;
    std::map<std::string, std::string> files;
    FontStore fonts;
    Target target = Target::Ansi;
    IrcColours ircColours = IrcColours::Mirc99;  // Project::ircColours
    Compass light = project::kDefaultLight;      // Project::light

    bool operator==(const ProjectExtras&) const = default;
};

class Document : public QObject {
    Q_OBJECT
public:
    // A blank canvas of the default size with no file behind it.
    explicit Document(QObject* parent = nullptr);

    // Replaces the document with the file at `path`. On failure the
    // document is unchanged, `error` says why and false is returned.
    bool load(const QString& path, QString* error);
    // Reads and parses the file at `path` into `out` without touching any
    // document, as the format its bytes and name give (artFormatOf: XBIN,
    // BIN or .ans); false and `error` on failure. A file whose iCE flag is off
    // but which sets a bright background opens with iCE on, as writeAnsi
    // writes it and `cli render` draws it: its blinking cells keep their
    // dark background and lose the blink, and those whose blink showed (not
    // on a blank glyph), as writeAnsi counts them, are marked
    // (Cell::lostBlink; openAsEditor). An .ans is read as `encoding`, or
    // with none as its bytes say (detectEncoding); an XBIN or BIN ignores it.
    // IRC text (irc::readIrcText, PLAN §8) is read for `txt` Irc, or for
    // Sniff when `encoding` is none, the name ends in .txt and the bytes
    // look like IRC text; `readIrc` (when given) says whether it was.
    static bool read(const QString& path, AnsiDocument* out, QString* error,
                     std::optional<TextEncoding> encoding = {}, TxtAs txt = TxtAs::Sniff,
                     bool* readIrc = nullptr);
    // What to tell the user when readRegular refused a path: "it is a
    // directory", "it is a FIFO, not a regular file", "it is over N MiB", or
    // for a missing or unreadable file the system's words alone ("Permission
    // denied"), as QFile gave them. None names the path; the caller puts it
    // before the message once.
    static QString readError(const RegularFileError& e);
    // Replaces the document with `doc`, read from `path`, unmodified and
    // with an empty undo stack: one layer, "Background", holding its cells
    // (LayerStack::fromCanvas), and active. Its marked cells (from read) are
    // the blink encode() reports lost until the document is next saved.
    void replace(AnsiDocument doc, const QString& path);
    // Starts over on a blank default-size canvas (one blank Background
    // layer) with no file and an empty undo stack.
    void clear();
    // The same on a blank `width` x `height` canvas with iCE colours `ice`
    // and target `target`. An IRC document's .ans encoding is UTF-8, which
    // keeps its glyphs; else CP437. The caller sees that the renderer can
    // show it (MainWindow::newCanvas).
    void clear(int width, int height, bool ice, Target target = Target::Ansi);

    // Reads the project (a .bwp zip or a project directory) at `path` into
    // `out` without touching any document; false and `error` (what
    // project::read refused) on failure.
    static bool readProject(const QString& path, project::Project* out, QString* error,
                            project::ReadNotes* notes = nullptr);
    // Replaces the document with `project`, read from `path` in `form`: its
    // layer stack (next layer id included; the bottom layer active), iCE,
    // SAUCE fields, extras and .ans encoding (Project::ansEncoding),
    // unmodified and with an empty undo stack. No cell counts as lost blink:
    // a project holds none to lose.
    void replace(project::Project project, const QString& path, FileForm form);
    // The document as a project: the layer stack, iCE, SAUCE, extras and the
    // encoding Save As writes an .ans in (textEncoding).
    project::Project project() const;
    // Marks the document modified, with no undo step to go back to its
    // unmodified state: one made rather than read (a scene opened as a
    // project) asks to be saved.
    void markUnsaved();

    // The bytes save() writes, and what they lose (see writeAnsi): the
    // visible composite, flattened through project::toAnsi with the
    // document's iCE and SAUCE fields, as an export or a snapshot writes
    // it. The cells are written as they show with the document's iCE setting (iceCell):
    // with iCE off a bright background is saved as blink, with it on blink
    // is saved as a bright background. So writeAnsi itself drops no blink, and
    // `blinkDropped` is the cells that lost their blink on open (read) and
    // that these bytes still write without one: the marked cells on the
    // canvas, wherever edits have taken them, that don't blink as saved (so
    // all of them with iCE on) and whose glyph shows. A marked cell that
    // blinks again is back; one moved or flipped is still lost; one erased or
    // drawn over is gone with its mark, and a copy carries a mark of its own,
    // so the count can run over what the file lost but never under what the
    // save loses. It gates the save (lossy()) until the next save. In XBIN
    // or BIN (`format`, see writeArt) the same cells, with the palette and
    // font an XBIN was opened with: XBIN writes them back, the others lose
    // them (paletteDropped, fontDropped). An .ans is written in `encoding`,
    // or with none in the document's own (textEncoding): the one its file
    // was read as or last saved in.
    AnsiOutput encode(ArtFormat format = ArtFormat::Ansi, std::optional<TextEncoding> encoding = {}) const;
    // The text encoding Save writes an .ans in: what the document's .ans was
    // read as (AnsiDocument::encoding), then what save() last made its file
    // in (AnsiOutput::encoding; CP437 for an XBIN or BIN). A project's is the
    // one it was saved with (Project::ansEncoding), which an export to an .ans
    // doesn't change. CP437 for a new document.
    TextEncoding textEncoding() const { return doc_.encoding; }
    // Writes `out` (from encode()) to `path` all or nothing. Refuses to
    // write over a project (project::isProject), as the CLI does. When the
    // .ans holds the whole document (flatHoldsAll), `path` becomes the
    // document's file and the undo stack is marked clean. Otherwise a
    // project stays the document's file, as unsaved as it was (an export);
    // a flat document takes `path` as its file but stays modified, with no
    // clean state left in its undo stack, until a project save. A flat
    // document saved to anything but an XBIN name (artFormatFor) drops the
    // palette and font it was opened with, as the file it is now holds none;
    // one saved to an XBIN drops the SAUCE letter spacing, aspect and font
    // name `out` says it left out (letterSpacingDropped, aspectDropped,
    // fontNameDropped), for the same reason. When `path` becomes the
    // document's file it takes `out`'s encoding (textEncoding), so Save
    // writes it the same way again.
    bool save(const QString& path, const AnsiOutput& out, QString* error);
    // Whether a flat .ans holds all of the document: one visible cells
    // layer, at (0, 0) and the canvas's size, compositing normally, and no
    // IRC budget, notes, snapshots or kept files besides it, nor, on a
    // project, a light other than north-west (light()). Its name, id
    // and locks are not art and don't count, nor are font copies, which no
    // cells layer uses (they're kept for a redo of a text layer).
    bool flatHoldsAll() const;
    // Writes project() to `path` as a zip (project::writeZip) or a directory
    // (project::writeDirectory), as `form` says, makes `path` the document's
    // file and `form` its form and marks the undo stack clean. A project
    // keeps no XBIN palette or font: the document drops them. On failure
    // the document is unchanged, `error` says why and false is returned.
    bool saveProject(const QString& path, FileForm form, QString* error);
    // The cells that lost their blink when the file was opened and that a
    // project save would keep without it, as encode() counts them; 0 after
    // any save.
    int lostBlinkOnOpen() const;

    // The snapshot that would be taken now (project::takeSnapshot on
    // project()): the next round and the .ans bytes, and in `out` what
    // writing them lost. Changes nothing; false and `error` if there is no
    // round left.
    bool nextSnapshot(project::Snapshot* snapshot, AnsiOutput* out, QString* error) const;
    // Adds `snapshot` to the project's snapshots as one undo command
    // ("Snapshot rN"), so it sets the modified flag and the next project
    // save writes it; undo takes it off again.
    void addSnapshot(project::Snapshot snapshot);
    // Sets the IRC budget (extras().ircBudget) as one undo command ("IRC
    // Budget"), so it sets the modified flag and the next project save
    // writes it; false, and nothing pushed, if it changes nothing. An .ans
    // can't hold it, so a flat save no longer holds all of the document
    // (flatHoldsAll) unless it is the default.
    bool setIrcBudget(const project::IrcBudget& budget);
    // The target (extras().target): what the editor offers, ANSI's 16
    // colours or IRC's 99. Set as one undo command ("Target"), as
    // setIrcBudget is; false if it changes nothing. An .ans can't hold it,
    // so an IRC target leaves a flat save not holding all (flatHoldsAll).
    Target target() const { return extras_.target; }
    bool setTarget(Target target);
    // The IRC colours (extras().ircColours, #496): 99, or 0-15 only. Set as
    // one undo command ("IRC Colours"), as setTarget is; false if it changes
    // nothing. Changes no cell. It emits targetChanged, since everything
    // that follows the target (the palette, the meter, the lint, the IRC
    // view) follows it too. An .ans can't hold it, so 16 leaves a flat save
    // not holding all (flatHoldsAll).
    IrcColours ircColours() const { return extras_.ircColours; }
    bool setIrcColours(IrcColours colours);
    // What IRC text of the document carries: ircColours() under the IRC
    // target, else 99 (sentIrcColours).
    IrcColours sentIrcColours() const { return bw::sentIrcColours(extras_.target, extras_.ircColours); }
    // Where the light comes from (extras().light, Project::light, #545):
    // what Tool Options' light shows and the light-aware brushes use. A
    // project opens with its own; a flat file or a new canvas keeps the one
    // the document had, the session's, since an .ans has nowhere to keep it.
    // setLight is not an undo step (like picking the active layer); on a
    // project (form() not Ansi) it marks the document modified, and an undo
    // back to the saved state no longer clears that, as markUnsaved. On a
    // flat document it only changes what a save as a project writes. A
    // project lit from elsewhere than north-west is not held by a flat
    // save (flatHoldsAll), so saving it as an .ans leaves it the file. Emits
    // lightChanged when it changes.
    Compass light() const { return extras_.light; }
    void setLight(Compass light);

    // The SAUCE record, iCE and the composite as one flat document.
    const AnsiDocument& ansi() const { return doc_; }
    // The visible composite of the layers.
    const Canvas& canvas() const { return doc_.canvas; }
    QString path() const { return path_; }
    FileForm form() const { return form_; }
    const ProjectExtras& extras() const { return extras_; }
    bool isModified() const { return modified_; }
    UndoStack* undoStack() { return &undo_; }

    DocumentFormat format() const { return {doc_.sauce, doc_.ice}; }
    // Pushes a format change as one undo command named `text`, which applies
    // it now; false, and nothing pushed, if it changes nothing.
    bool setFormat(const DocumentFormat& format, const QString& text);
    // The SAUCE dialog's record: its text fields and date replace the
    // document's, the rest of the record (flags, font, sizes) stays.
    bool setSauceFields(const Sauce& fields);
    // iCE colours on or off, and the SAUCE iCE flag with them. Each live
    // text layer with a style is redrawn with the new setting in the same
    // step (bw::iceEdit); undo puts back the cells it showed before.
    bool setIce(bool on);
    // 8 or 9 px cells: the SAUCE letter-spacing flag, 8 px or 9 px. Adds a
    // fresh SAUCE record if there is none.
    bool setLetterSpacing(int px);
    // Sets the format without the stack; the undo commands call this.
    void applyFormat(const DocumentFormat& format);

    // Canvas Size (PLAN §5, bw::resizeCanvas): the canvas made width by
    // height, the old one placed at `anchor`, as one undo step ("Canvas
    // Size") that also moves the view's selection and cursor with the cells
    // (`selection` and `cursor` are the view's now; undo puts them back).
    // False, with the reason in `error`, for a size canvasSizeProblem
    // refuses; true and nothing pushed when the size is the canvas's.
    bool resizeCanvas(int width, int height, Anchor anchor, const Selection& selection, Cursor cursor,
                      QString* error = nullptr);

    // Crop to Selection (PLAN §5, bw::cropCanvas): the canvas made the
    // selection's bounding rectangle, as one undo step ("Crop to Selection")
    // that leaves nothing selected; `selection` and `cursor` are the view's
    // now. False, with the reason in `error`, when nothing is selected or
    // canvasSizeProblem refuses the size; true and nothing pushed when the
    // selection is the whole canvas.
    // An agent's edit (PLAN §9): the layers, canvas size, format, palette and
    // target made `after`'s as one undo step called `text`. The fonts, files,
    // notes, IRC budget and light stay the document's. `selection` is the
    // view's now and `selectionAfter` the one the step leaves. `step`, not 0,
    // is the step's number, which contentStep() gives while it is the newest.
    void replaceContent(project::Project after, LayerId active, const Selection& selection,
                        const Selection& selectionAfter, Cursor cursor, const QString& text, std::uint64_t step);
    std::uint64_t contentStep() const;

    bool cropToSelection(const Selection& selection, Cursor cursor, QString* error = nullptr);

    // Trim (PLAN §5, bw::trimBounds): the canvas cut to the smallest
    // rectangle holding every cell of the composite that isn't blank
    // (irc::isEdgeBlank, the lint's rule), as one undo step ("Trim"); the
    // selection moves with the cells and is cut to the canvas. False, and
    // nothing pushed, when there is nothing to trim, with the reason in
    // `why`: "no edge is blank", or "the canvas is blank" when every cell
    // is, which is left as it is.
    bool trim(const Selection& selection, Cursor cursor, QString* why = nullptr);

    // ---- palette (PLAN §8, Palettes) -----------------------------------------

    // The 16 colours an indexed cell shows: the document's own
    // (AnsiDocument::palette: an XBIN's, a project's, or one set here), or
    // kPalette.
    Palette palette() const { return doc_.palette.value_or(kPalette); }
    // Sets the palette as one undo command named `text` ("Palette"): the
    // cells stay, so every indexed cell shows the new entry. Nothing is the
    // standard palette. False, and nothing pushed, if it changes nothing.
    // A project and an XBIN save it; an .ans or BIN save drops it, a loss
    // the save reports (paletteDropped).
    bool setPalette(std::optional<Palette> palette, const QString& text);
    // Which cells remapColours maps: the selection on the active layer, the
    // active layer, or every layer whose cells are art (cells, pixels and
    // text layers without a source; not live text, generator or reference
    // layers, whose cells are drawn from something else).
    enum class RemapScope { Selection, Layer, Document };
    // Maps the indexed colours of the cells `scope` names (bw::remapEdit;
    // `selection` in canvas cells for Selection) as one undo command,
    // "Remap Colours". The active layer must be editable() for Selection and
    // Layer. Returns how many cells changed, and in `styleCount` (if given)
    // how many layers' text styles were mapped with them; both 0, and nothing
    // pushed, when nothing changed or the layer can't be edited (`error` says
    // which). A style-only remap returns 0 with `styleCount` above 0. In
    // `skipped` (if given) how many layers Document skipped.
    int remapColours(const ColourMap& map, RemapScope scope, const CellRect& selection = {}, QString* error = nullptr,
                     int* skipped = nullptr, int* styleCount = nullptr);
    // Colours > Snap to Micron Colours (#491 slice 3, PLAN §17): each RGB
    // colour of the active layer's cells in `selection` (canvas cells), or
    // of the whole layer when it is empty, becomes the nearest twelve-bit
    // colour (bw::micronSnapEdit), as one undo command, "Snap to Micron
    // Colours". Indexed colours and the layer's style stay. The active layer
    // must be editable(). Returns how many cells changed; 0, and nothing
    // pushed, when none did or the layer can't be edited (`error` says
    // which).
    int snapToMicronColours(const CellRect& selection = {}, QString* error = nullptr);
    // Colours > Snap to IRC 16 Colours (#611): as snapToMicronColours, each
    // RGB colour becomes irc::fold16's palette colour (bw::ircFoldEdit), one
    // undo command, "Snap to IRC 16 Colours". Same returns and `error`.
    int snapToIrc16Colours(const CellRect& selection = {}, QString* error = nullptr);
    // Fit to Palette: the palette becomes `palette` (nothing: the standard
    // one) and every layer remapColours' Document scope maps is mapped by
    // fitColourMap from the old palette to it, its cells and the colours
    // its style names (remapStyles), so the art looks as it did as near as
    // the new 16 allow, as one undo command, "Fit to Palette". `lost` (if
    // given) gets the composite's cells that show another colour after it
    // (lookChanged: the layers and style ramps it leaves count too),
    // `skipped` the layers left as they were. False, and nothing pushed,
    // when neither the palette nor any cell or style would change.
    bool fitToPalette(std::optional<Palette> palette, int* lost = nullptr, int* skipped = nullptr);

    // ---- layers ------------------------------------------------------------

    const LayerStack& layers() const { return stack_; }
    // The layer the tools edit; 0 only while the stack is being replaced.
    LayerId activeLayer() const { return active_; }
    const Layer* active() const { return stack_.find(active_); }
    // True while cellsChanged is emitted for a layer step or an iCE switch
    // that leaves the active layer, its cells and its place as they were (a
    // hide or a show, a mode or a style, another layer's text, move, add or
    // delete, or the undo or redo of one). A tool's cells are still there to
    // land on (PLAN §4 Selections).
    bool cellsKept() const { return cellsKept_; }
    // Makes the layer active (not an undo step). Emits layersAboutToChange
    // first, so a floating selection lands on the layer it was lifted from,
    // then activeLayerAboutToChange and activeLayerChanged. False if the
    // stack doesn't hold it.
    bool setActiveLayer(LayerId id);
    // The active layer's cells as a canvas the document's size
    // (bw::layerCanvas): what the tools read and build their edits on.
    const Canvas& layerCanvas() const { return layerCanvas_; }
    // What erasing leaves on the active layer: a blank cell on the bottom
    // layer of cells, so the art stays opaque as an .ans is, and a
    // transparent cell anywhere else, so the layer beneath shows.
    Cell blankCell() const;
    // How a paste writes a half pixel on the active layer (pasteCell): as
    // the half-block tools plot on it, with the document's iCE setting.
    PastePixels pastePixels() const;
    // What the visible layers under the active one show at canvas cell
    // (x, y) (compositeCellBelow): what a clear cell of the active layer
    // shows through to, without the layers above it.
    Cell shownBelow(int x, int y) const;
    // Whether edit() takes edits now: an active cells, text or pixel layer
    // that is visible and not locked, and not a live text layer (one with a
    // source: its cells are drawn from it).
    bool editable() const;
    // Why edit() takes no edits now, as the status bar says it (\"the layer
    // is locked\"…), or nothing when editable() is true.
    QString editProblem() const;

    // The layer panel's changes, each one undo command (UndoStack) that
    // applies it now; each emits commandAboutToPush, and then
    // layersAboutToChange before it is pushed.
    // A new layer is the canvas's size, all transparent, named "Layer N",
    // goes just above the active layer and becomes active; undo removes it
    // and makes the layer that was active active again. Returns its id.
    LayerId addLayer(LayerKind kind);
    // A live text layer of `source` (text.h) with its top-left cell at
    // (x, y), named "Text N", the same way: one undo step, just above the
    // active layer and made active. 0 when the source can't be drawn with
    // fontSources() and `held`, files the caller holds on to (the Text
    // tool's font, picked from a folder or project since gone). A TheDraw
    // font from either is copied into the project's fonts, as
    // setLayerProperties copies one from the folder. With `style` the layer
    // has it from the start, drawn with the document's iCE setting, in the
    // same step (a text style dropped from the Library); 0 when the styled
    // text can't be drawn, or when its TheDraw font would be a 17th file the
    // project's text layers use (fontLimitRefused).
    LayerId addTextLayer(const TextSource& source, int x, int y, const FontStore* held = nullptr,
                         const std::optional<TextStyle>& style = std::nullopt);
    // A reference layer showing `picture` (layer.h), named "Reference N", on
    // top of the stack and made active: one undo step. 0 when the project
    // writer would refuse the picture (project::layerReferenceProblem).
    LayerId addReferenceLayer(ReferenceImage picture);
    // A generator layer with its files (project paths, each under
    // scripts/<id>/, generator.json among them), as generator::add made
    // them on a copy of project(): goes just above the active layer and
    // becomes active, one undo command ("Add Generator Layer"); undo takes
    // the layer and its files away and makes the layer that was active
    // active again, redo puts both back. The layer keeps its id, which
    // must be the one the stack gives next (the stack is as the copy
    // was), with no kept file under its directory. Returns the id, or 0
    // and nothing pushed when any of that doesn't hold.
    LayerId addGeneratorLayer(Layer layer, std::map<std::string, std::string> files);
    // Takes back a text layer addTextLayer made that holds no text, when the
    // steps after its own, done or undone, only change its properties (its
    // typing): the layer goes and so do those steps, with nothing left to
    // redo. False otherwise.
    bool dropNewTextLayer(LayerId id);
    // Gives a live text layer the source `source` (a new text, setting or
    // face) as one command named `text`; its undo puts back the source and
    // the cells it replaced. Keystrokes of one run of typing (the same
    // non-zero `typingRun`) fold into one step. False if the layer isn't a
    // live text layer, the source is its own or it can't be drawn with
    // fontSources() and `held`; a TheDraw font from the folder or `held` is
    // copied as above.
    bool setTextSource(LayerId id, TextSource source, const QString& text, std::uint64_t typingRun = 0,
                       const FontStore* held = nullptr);
    // Bakes the layer into a cells layer of the cells it shows (bakeEdit,
    // the document's iCE setting), one undo step: "Bake Text" for a live
    // text layer, "Bake Generator" for a generator layer (the cells its
    // last run left; its scripts/<id>/ files stay kept, so undo has them),
    // "Bake Layer Style" for a cells or pixels layer with a style (its
    // styled cells; a style with every effect off only goes). Undo gives
    // back the layer as it was. False for any other layer.
    bool bakeLayer(LayerId id);
    // Whether bakeLayer bakes the layer.
    static bool canBake(const Layer* layer);
    // Layer > Duplicate Layer (PLAN §5): a copy of the layer with every
    // property but its id, named "<name> copy" ("<name> copy 2"… when that is
    // taken), just above it and made active; a generator layer's copy gets a
    // copy of its scripts/<id>/ files under its own id. One undo step,
    // "Duplicate Layer"; undo takes the copy (and those files) away and makes
    // the layer that was active active again. Returns the copy's id, or 0
    // and nothing pushed when canDuplicate is false.
    LayerId duplicateLayer(LayerId id);
    // Whether duplicateLayer copies the layer: the stack holds it, and a
    // project could hold the copy too (project::kMaxLayers layers,
    // project::kMaxTotalCells cells; a generator's copy needs a free id).
    bool canDuplicate(LayerId id) const;
    // Layer > Merge Down (PLAN §5): the layer merged into the one just under
    // it (mergeLayers, merge.h, with the document's iCE setting), which
    // stays, keeps its properties and becomes active; the layer goes. One
    // undo step, "Merge Down", whose undo puts both layers back exactly and
    // makes the layer that was active active again. False, with nothing
    // pushed and `why` set when given, when mergeDownProblem says why.
    bool mergeDown(LayerId id, QString* why = nullptr);
    // Why mergeDown refuses the layer, as the status bar says it, or nothing
    // when it merges. With `cells` false only what the Layer menu's item
    // reads (the layers, their kinds, visibility, locks and modes) is
    // checked, not their cells, their size or the composite the merge
    // would leave (mergeKeepsPicture, merge.h).
    std::optional<QString> mergeDownProblem(LayerId id, bool cells = true) const;
    // Deletes the layer; the one below it (or, for the bottom one, the new
    // bottom) becomes active if it was. The last layer can't be deleted.
    bool removeLayer(LayerId id);
    // Moves the layer to `index` (bottom first, clamped to the top).
    bool moveLayer(LayerId id, std::size_t index);
    // Replaces the layer's properties but its id, as one command named
    // `text`; false if it changes nothing, or gives a text source to a layer
    // that isn't a text layer or one that can't be drawn with fontSources()
    // (textSourceProblem), or a style the layer can't hold or draw
    // (layerStyleProblem: a styled text box too large among them); a refused
    // request changes nothing and pushes no step. A TheDraw font taken from
    // the fonts folder is copied into the project's fonts (extras().fonts),
    // so the step's redo and the project's save have it whatever the folder
    // holds later. A change of visibility (or mode, kind, offset, style)
    // recomposites the cells the layer covers; a change of a live text
    // layer's source redraws its cells from it, and its undo puts back the
    // cells it replaced (bw::applyEdit). Any other change keeps the cells.
    bool setLayerProperties(LayerId id, LayerProperties props, const QString& text);
    // Shows an offset without changing the layer or undo history. `from`
    // is the bounds currently shown; recomposites their union with the new
    // bounds, or just `from` if another command has removed the layer.
    void previewLayerOffset(LayerId id, CellRect from, QPoint to);

    // The fonts folder's catalogue (PLAN §15), where TheDraw faces not yet
    // in the project are found; null when no folder is set. Kept across
    // opening and closing documents.
    void setFontsFolder(std::shared_ptr<const FontCatalogue> catalogue);
    void scanFontsFolder(const QString& folder);
    bool fontsScanning() const;
    const FontCatalogue* fontsFolder() const { return fontsFolder_.get(); }
    // The same, shared: its faces last as long as it is held.
    std::shared_ptr<const FontCatalogue> sharedFontsFolder() const { return fontsFolder_; }
    // Where a text source's TheDraw face is looked up: the project's copies,
    // then the fonts folder.
    FontSources fontSources() const;
    bool renameLayer(LayerId id, const QString& name);
    bool setLayerVisible(LayerId id, bool visible);
    bool setLayerAlphaLocked(LayerId id, bool on);
    bool setLayerLocked(LayerId id, bool on);
    bool setLayerMode(LayerId id, LayerMode mode);

    // ---- generator layers (PLAN §7) ----------------------------------------

    // A kept file (extras().files), or nothing.
    std::optional<std::string> keptFile(const std::string& path) const;
    // The generator layer's spec (generator::layerSpec on the kept files);
    // nothing, and `error`, for a layer that isn't a generator or a
    // generator.json that can't be read.
    std::optional<generator::Spec> generatorSpec(LayerId id, QString* error = nullptr) const;
    // Sets the declared parameter `name` of generator layer `id` to `value`
    // as one undo command ("Generator Parameter") through the layers'
    // property commands: params.json, kept in the project's files, is
    // rewritten with every declared parameter (generator::withParam), and
    // the layer's cells stay as they are until a run for the new params
    // lands (applyGeneratorRun). Then emits generatorRunWanted with the
    // command's serial. Undo and redo put back the params and the cells
    // the step had before and after, and run nothing. False, and `error`,
    // and nothing pushed, for a layer that isn't a generator, a spec or
    // params.json that can't be read, a parameter it doesn't declare, a
    // value it can't take or a locked layer ("The layer is locked"); false
    // when it changes nothing. A hidden layer takes the edit.
    bool setGeneratorParam(LayerId id, const std::string& name, const generator::ParamValue& value,
                           QString* error = nullptr);
    // Asks for a run of generator layer `id` with its params as they are:
    // emits generatorRunWanted(id, 0). False for a layer that isn't a
    // generator, and for a locked one (`error` says so, nothing is emitted).
    // Where the undo stack stands now is kept: the run's result
    // is dropped if an edit was undone after this (applyGeneratorRun).
    bool requestGeneratorRun(LayerId id, QString* error = nullptr);
    // A run's cells landing for generator layer `id`: `serial` from
    // generatorRunWanted, and the params.json and generator.json the run
    // read (nothing for none). Taken only while the layer still has those
    // files. For a parameter step (serial not 0) the step must be done and
    // the newest on the layer's generator in the whole undo stack (a newer
    // one, even undone, holds the step's cells as they are): it is amended
    // so its cells after are `cells`, which become the layer's, and no step
    // is added (when they differ from what it had, a saved state that held
    // the step is no longer clean: UndoStack::resetClean). For serial 0,
    // `cells` other than the layer's are one undo command, "Run Generator",
    // unless the stack has moved since the run was asked for and has
    // something to redo: an edit undone while the run went, which pushing
    // would discard, overtakes it. A serial 0 result for a locked layer is
    // dropped (a Run in flight when the lock came): a parameter step's run
    // (serial != 0) still lands, as it finishes an edit made before the lock.
    // False when the result is out of date and was dropped.
    bool applyGeneratorRun(std::uint64_t serial, LayerId id, const std::optional<std::string>& params,
                           const std::optional<std::string>& spec, Canvas cells);

    // Pushes `edit`, built on layerCanvas(), as one undo command on the
    // active layer, which applies it now. Undo reverts it and emits
    // cursorRequested(before); redo applies it again and emits
    // cursorRequested(after). The edit is fitted to the layer first
    // (fitLayerEdit): transparent cells stored plain, a half pixel pasted
    // onto a cells layer put over what shows below it (shownBelow), a pixel
    // layer's cells as pixels, and under the alpha lock no cell cleared or
    // made opaque. Its pairs are left whole (settleWide), then its lost-blink
    // and dither marks settled against the layer's cells (settleMarks): a
    // drawn cell keeps the lost-blink mark of the cell it is drawn over only
    // when the save writes the two alike, a lead judged as written, and its
    // dither mark only when the two look the same, and a moved or copied
    // cell (and the ramp gradient's dither) keeps its own. An edit is
    // refused, and false returned, when the document
    // isn't editable(), when a pixel layer can't hold it (a glyph, a
    // shade), when it is a move the alpha lock would cut (it would clear a
    // cell) and when it changes no cell of the layer.
    bool edit(const CellEdit& edit, Cursor before = {}, Cursor after = {});
    // What `edit` (built on layerCanvas()) would make of the composite,
    // without applying it: each cell it changes, before and after, as the
    // canvas shows it. Empty when edit() would refuse it. The tools preview
    // their drags with it. While the stack shows a reference layer,
    // `layerCells` (if given) gets the active layer's cells the edit
    // changes, in canvas cells, each `after` as the layer composites it
    // (its styled cells, on a styled layer: all of them), for coverageAbove;
    // otherwise it is left empty.
    CellEdit previewEdit(const CellEdit& edit, CellEdit* layerCells = nullptr);
    // The glyphs `edit` (built on layerCanvas()) writes that the active
    // layer can't hold, which make edit() refuse it: on a pixel layer, each
    // opaque cell's glyph but a blank, █ ▀ or ▄ (halfBlocks), once each, in
    // reading order. Empty on any other layer. A floating selection checks
    // its landing with it (SelectTool::stamp).
    std::vector<Glyph> unheldGlyphs(const CellEdit& edit) const;

    // The cells an edit changes: those whose before and after differ
    // (identical, so a mark moving counts).
    static QRegion changedCells(const CellEdit& edit);

signals:
    // A text layer change was refused because its TheDraw font would be over
    // kMaxFontFiles files in use: a project can't hold more. Nothing changed.
    void fontLimitRefused(const QString& why);
    // Cells (in cell coordinates) that now hold something else.
    void cellsChanged(const QRegion& cells);
    // Cells where a layer's cells changed or a layer edit, offset preview or
    // generator run moved them, whether or not the composite changed there
    // (cellsChanged): what the art covers of a reference layer
    // (coverageAbove) may have changed. Emitted only while the stack shows a
    // reference layer; a change that emits layersChanged doesn't emit it.
    void layerCellsChanged(const QRegion& cells);
    // The active layer's own cells or place changed where the composite
    // stayed as it was, so no cellsChanged: an edit under a layer that covers
    // it, or its undo or redo; a covered layer's move; Bake Layer of a style
    // the compositor draws. The cells under a tool changed all the same.
    void activeCellsReplaced();
    // The whole canvas was replaced (open, new): sizes may have changed.
    void reset();
    void modifiedChanged(bool modified);
    // light() changed (setLight, or a project opened with another).
    void lightChanged(Compass light);
    // An undo command was done or undone: the cursor goes back to where it
    // was when the edit was made (undo) or where the edit left it (redo).
    void cursorRequested(bw::Cursor cursor);
    // A Canvas Size step was done or undone: the view's selection is to be
    // this one (after the canvas has its new size; see canvasResized).
    void selectionRequested(const bw::Selection& selection);
    // The canvas changed size in a Canvas Size step, its undo or redo; the
    // undo stack, path and everything else reset covers stay as they were.
    // Emitted before layersChanged, cellsChanged, selectionRequested and
    // cursorRequested, so the views take the size first.
    void canvasResized();
    // The file behind the document or its form (form()) changed.
    void pathChanged(const QString& path);
    // textEncoding() changed: on open, new or a save that made the file the
    // document's in another encoding.
    void encodingChanged();
    // save() or saveProject() wrote `path`, whether or not it is now the
    // document's file (an .ans exported from a project is not). The recent
    // list (recent_files.h) follows it.
    void fileWritten(const QString& path);
    // The SAUCE record or the iCE setting changed (not on open or new; see
    // reset). The cell width may have changed with it.
    void formatChanged();
    // A layer panel change or a change of active layer is about to be made:
    // a tool lands what it holds on the layer it was editing.
    void layersAboutToChange();
    // setActiveLayer is about to make `id` active, after layersAboutToChange
    // and outside any undo command, so a handler may push or undo steps.
    void activeLayerAboutToChange(bw::LayerId id);
    // The stack's layers or their properties changed (also on open, new,
    // and their undo and redo).
    void layersChanged();
    void activeLayerChanged(bw::LayerId id);
    // extras().ircBudget changed (setIrcBudget, its undo and redo; not on
    // open or new, see reset).
    void ircBudgetChanged();
    // target() or ircColours() changed (setTarget, setIrcColours, their undo
    // and redo; not on open or new, see reset).
    void targetChanged();
    // palette() changed: a palette or remap step, its undo or redo, or a
    // save to a file that holds none (not on open or new, see reset).
    void paletteChanged();
    // The XBIN font the document draws in (AnsiDocument::font) went: a save
    // to a file that holds none (not on open or new, see reset).
    void fontChanged();
    // A command (a layer panel change, a text source, a format, the IRC
    // budget, a snapshot) is about to be pushed: emitted first, before the
    // command reads the document and outside any undo command, so a handler
    // may push or undo steps; the Text tool takes back an empty layer its
    // edit made here (dropNewTextLayer), which the command's steps would
    // otherwise come after. The command then works on the document as the
    // handler left it, and does nothing when its layer has gone.
    void commandAboutToPush();
    // setFontsFolder set another catalogue.
    void fontsFolderChanged();
    // A generator layer's params.json or cells changed through a generator
    // step (setGeneratorParam, a run landing, their undo and redo).
    void generatorChanged(bw::LayerId id);
    // A run of the generator layer is wanted: after setGeneratorParam (for
    // the step `serial`) or requestGeneratorRun (serial 0). Nothing runs
    // until something that may run it hears this (the app's GeneratorRunner,
    // after asking).
    void generatorRunWanted(bw::LayerId id, quint64 serial);

private:
    friend class LayerEditCommand;
    friend class LayerStackCommand;
    friend class LayerPropsCommand;
    friend class MergeDownCommand;
    friend class SnapshotCommand;
    friend class IrcBudgetCommand;
    friend class TargetCommand;
    friend class IrcColoursCommand;
    friend class FormatCommand;
    friend class CanvasSizeCommand;
    friend class ContentCommand;
    friend class PaletteCommand;

    void setModified(bool on);
    // Copies the TheDraw font file `face` names from the fonts folder (or
    // `held`) into the project's fonts, if it isn't there; a pixel face
    // needs none.
    void keepFont(const FaceRef& face, const FontStore* held = nullptr);
    // Whether `face` on a text layer (`replaced`, or a new one if null) is
    // allowed: emits fontLimitRefused and returns false when it would be a
    // 17th font file in use.
    bool fontCountAllowed(const FaceRef& face, const Layer* replaced);
    // `pattern` ("Layer %1") with the first number no layer's name takes.
    std::string freeLayerName(const QString& pattern) const;
    // mergeDownProblem, and with `cells` the merged layer in `out` (when
    // given) when there is none.
    std::optional<QString> checkMergeDown(LayerId id, bool cells, Layer* out) const;
    // "<name> copy", or "<name> copy N" (the lowest N from 2 free).
    std::string copyLayerName(const std::string& name) const;
    void applyIrcBudget(const project::IrcBudget& budget);
    void applyPalette(const std::optional<Palette>& palette);
    void applyTarget(Target target);
    void applyIrcColours(IrcColours colours);
    CompositeOptions compositeOptions() const { return {doc_.ice, Cell{}}; }
    // shownBelow, for fitLayerEdit
    std::function<Cell(int, int)> below() const;
    // Whether the stack has a visible reference layer with a picture.
    bool showsReference() const;
    // layerCellsChanged for `cells`, while showsReference().
    void touchLayerCells(const QRegion& cells);
    // The cells of `rect` (canvas cells) where layer cells `a` at offset
    // `aAt` and `b` at `bAt` show other cells (a transparent cell past
    // either's edges).
    static QRegion otherCells(const Canvas& a, QPoint aAt, const Canvas& b, QPoint bAt, CellRect rect);
    // Starts over with `stack`, its bottom layer active.
    void resetLayers(LayerStack stack);
    // Canvas Size, Crop to Selection and Trim: the step pushed with `text`.
    bool resizeCanvasBy(const QString& text, int width, int height, CellShift shift, const Selection& selection,
                        const Selection& after, Cursor cursor, QString* error);
    // A Canvas Size step's stack (or the one before it), the active layer
    // kept, then the selection and cursor the view is to show.
    // One side of a ContentCommand: the stack's order, and the layers the
    // other side doesn't have as they are here.
    struct Content {
        int width = 0, height = 0;
        std::vector<LayerId> order;
        std::map<LayerId, Layer> layers;
        LayerId active = 0;
        DocumentFormat format;
        std::optional<Palette> palette;
        Target target = Target::Ansi;
        IrcColours ircColours = IrcColours::Mirc99;
        Selection selection;
        Cursor cursor;
    };
    void applyContent(const Content& content);
    void applyCanvasSize(LayerStack stack, const Selection& selection, Cursor cursor);
    // The layer edit (Layer::cells coordinates) applied to layer `id`
    // forwards or backwards: the layer, the composite and layerCanvas()
    // updated and cellsChanged emitted.
    void applyLayerEdit(LayerId id, const CellEdit& layerEdit, bool revert);
    // Recomposites the canvas cells in `rect` (clipped to the canvas) and
    // returns those whose composite changed.
    QRegion recomposite(CellRect rect);
    // The layer commands' steps: no undo, no layersAboutToChange.
    LayerId insertLayer(Layer layer, std::size_t index);
    Layer takeLayer(LayerId id);
    void placeLayer(LayerId id, std::size_t index);
    // Applies the edit (`revert`: undoes it, bw::applyEdit) to its layer.
    void putProperties(const LayerPropsEdit& edit, bool revert);
    // Merge Down's step: `upper` (its id) taken out of the stack into
    // `upper` and the lower layer given `lower`'s after, or (`revert`) the
    // lower layer given `lower`'s before and `upper` put back at `index`.
    // One recomposite of both layers' cells, one layersChanged and one
    // cellsChanged where the composite changed, then `active` made active.
    void putMergeDown(Layer& upper, std::size_t index, const LayerPropsEdit& lower, LayerId active, bool revert);
    // Gives generator layer `id` the params.json `params` (nothing: none)
    // and the cells `cells`.
    void putGenerator(LayerId id, const std::optional<std::string>& params, const Canvas& cells);
    void makeActive(LayerId id);
    void refreshLayerCanvas();

    AnsiDocument doc_;
    LayerStack stack_;
    LayerId active_ = 0;
    Canvas layerCanvas_{0, 0};
    QString path_;
    FileForm form_ = FileForm::Ansi;
    ProjectExtras extras_;
    std::shared_ptr<const FontCatalogue> fontsFolder_;
    class FontScanner* fontScanner_ = nullptr;
    UndoStack undo_;
    // The marked cells count as lost (encode): from an open that marked
    // some until the next save, which leaves no blink of that file to lose.
    bool countLostBlink_ = false;
    bool modified_ = false;
    // The last generator step's serial (setGeneratorParam).
    std::uint64_t generatorSerial_ = 0;
    // How often the undo stack's index has changed (a push, an undo, a
    // redo, a clear), and its count when each layer's last Run was asked
    // for (requestGeneratorRun).
    std::uint64_t undoMoves_ = 0;
    // cellsKept()
    bool cellsKept_ = false;
    std::map<LayerId, std::uint64_t> runAsked_;
};

} // namespace bw
