#pragma once
// The main window: the canvas view in a scroll area, the Toolbox and Tool
// Options docks on the left, the 1x preview, palette, Layers, Library, Lint
// and IRC View docks on the right, the glyph bar at the bottom, the F-key
// glyph set in the status bar, and the File, Edit, View, Colours, Glyphs,
// Tools, Selection, Layer, Window and Help menus. File > SAUCE... and the
// View menu's iCE and letter-spacing toggles live in main_window_format.cpp;
// the docks, the Layer and Window menus and the saved layout in
// main_window_docks.cpp; projects (opening and saving them, snapshots) in
// main_window_project.cpp; the IRC row meter beside the canvas, View > IRC
// and File > Export IRC Text... in main_window_irc.cpp; generator runs and
// the trust they ask for in main_window_generators.cpp.

#include "blockwright/canvas_renderer.h"

#include "document.h"
#include "help_docs.h"
#include "recovery.h"

#include "blockwright/micron.h"
#include "blockwright/samples.h"
#include "blockwright/scene_starter.h"
#include "blockwright/stamp_slice.h"

#include <QHash>
#include <QSet>
#include <QMainWindow>

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QAction;
class QDockWidget;
class QFileDialog;
class QLabel;
class QMenu;
class QScrollArea;
class QTimer;

namespace bw {

namespace generator {
struct Spec;
}

namespace library {
struct PrefabEntry;
struct TextStyleEntry;
}

class CanvasView;
class GeneratorRunner;
class IrcMeter;
class PaletteWidget;
class PreviewWidget;

// The file Save As writes for the name its dialog returned: that name, with
// "." + `suffix` added if it has no suffix. The dialog only confirmed
// replacing the name it returned, so replacing a file under an added suffix
// needs asking.
struct SavePath {
    QString path;
    bool confirmOverwrite = false;
};
SavePath resolveSavePath(const QString& chosen, const QString& suffix = QStringLiteral("ans"));

// Sets up `dialog` for Save As starting at `path`, with filters for ANSI art,
// Blockwright projects, XBIN and BIN: the project filter, and ".bwp",
// selected when `project`, else the one `path`'s name gives (artFormatFor:
// XBIN and ".xb", BIN and ".bin", else ANSI art and ".ans"). It adds the
// selected filter's suffix itself, so its own overwrite check sees the name
// that will be written.
//
// ANSI art comes as two filters, CP437 and UTF-8 (the same *.ans); the one
// for `encoding` is the one selected for an .ans.
void configureSaveDialog(QFileDialog& dialog, const QString& path, bool project = false,
                         TextEncoding encoding = TextEncoding::Cp437);

// The text encoding Save As writes an .ans in when `filter` is the name
// filter chosen in a dialog configureSaveDialog set up: CP437 or UTF-8 for
// the two ANSI art filters, nothing (the document's own) for any other.
std::optional<TextEncoding> saveFilterEncoding(const QString& filter);

// File > Open's name filters. "ANSI art (*.ans)" and the filters naming
// several formats read an .ans in the encoding its bytes give
// (detectEncoding); "ANSI art, CP437 (*.ans)" and "ANSI art, UTF-8 (*.ans)"
// read it as that one.
QStringList openNameFilters();
// The text encoding File > Open reads an .ans in when `filter` is the one of
// openNameFilters chosen: CP437 or UTF-8 for the two that name one, nothing
// (detectEncoding) for any other.
std::optional<TextEncoding> openFilterEncoding(const QString& filter);
// How File > Open reads a .txt when `filter` is the one chosen: as IRC text
// for "IRC text (*.txt)", as an .ans for the two that name an encoding, and
// as its bytes say (Document::read) for any other.
TxtAs openFilterTxt(const QString& filter);

// What a lossy save or snapshot loses, one line per kind of loss
// (Unwritable::loss). For a CP437 .ans (out.encoding), XBIN or BIN: glyphs
// with no CP437 code; glyphs it can't hold whole, a lead (a wide glyph) and
// a cluster written as its base, each with what it is written as ("中 at
// 3,0 written as ?", "♥ U+FE0F at 0,1 written as ♥"); glyphs whose byte
// .ans reads as a control code. For a UTF-8 one, which holds every glyph:
// control characters, and leads whose glyph a terminal wouldn't draw two
// columns wide. The glyphs are named: up to three distinct ones, each with
// its cell (column,row from 0) or its count and first cell, then "and N
// more"; a control, format or combining character as U+XXXX, never raw.
// With `countWide` (snapshots), the leads are counted rather than named:
// "12 wide glyphs written as ?".
QString lossDescription(const AnsiOutput& out, bool countWide = false);

// What reading a UTF-8 .ans dropped (ReadLoss), as openFile shows it in the
// status bar: "3 combining code points past 16 dropped at 4,0; 12 clusters
// read as their base: too many distinct clusters". Empty when nothing was.
QString readLossDescription(const ReadLoss& loss);

// The same for IRC text's losses (irc::unwritable), worded as a UTF-8
// .ans's with "IRC text" for "a UTF-8 .ans"; empty when nothing is lost.
QString ircLossDescription(const std::vector<Unwritable>& lost);
// The same for a Micron page's (micron::unwritable), and the code points
// NomadNet drops; empty when nothing is lost.
QString micronLossDescription(const std::vector<Unwritable>& lost);

// The status-bar message for typed or committed `text` whose glyphs
// isTypeable refuses: for each glyph CP437 has but .ans can't hold, its byte
// and the control code .ans reads it as ("○ is CP437 0x09, which .ans reads
// as TAB"), then the glyphs with no CP437 code; then "; not typed". A
// control, bidi override or invisible character is named as U+XXXX
// (quotedGlyph), set off from the glyphs beside it by a space. That is the
// CP437 typing policy's; under the Unicode one (the IRC target or a UTF-8
// .ans, typingPolicy; PLAN §16) only the controls a UTF-8 .ans or IRC text
// can't hold are refused ("U+2028 can't be held in a UTF-8 .ans", "… in IRC
// text" under IRC), and a cluster past 16 code points. Every message ends
// with the `target` and `encoding` the policy follows (#350 slice 2): "★
// has no CP437 code; not typed (target: ANSI, CP437)".
// The target as the status bar and messages name it: ANSI, IRC or Micron.
QString targetDisplayName(Target target);
QString rejectedGlyphsMessage(const QString& text, Target target = Target::Ansi,
                              TextEncoding encoding = TextEncoding::Cp437);
// The question Save asks before a lossy save (AnsiOutput::lossy) as .ans
// (or the XBIN or BIN `format` names), or, with `project`, as a project
// (which keeps every glyph, so only blink lost on open and an XBIN's palette
// and font count). Blink lost on open is stated as what happened on open,
// not as something this save loses, as the cells may have been put back.
// A CP437 .ans whose '?' cells a UTF-8 one would keep says how many, and to
// Save As "ANSI art, UTF-8 (*.ans)".
QString saveWarning(const AnsiOutput& out, bool project = false, ArtFormat format = ArtFormat::Ansi);

class SelectTool;
class AgentLink;
class GlyphBar;
class HelpWindow;
class IrcViewDock;
class NomadNetViewDock;
class LayersDock;
class LibraryDock;
class LintDock;
class ToolOptions;
class Toolbox;
class ToolRegistry;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    // Commits a focused dock edit, ends the view's drag and silences the
    // document before teardown (#237, #241).
    ~MainWindow() override;
    // The size a new window opens at on a screen whose work area is
    // `available`, before any saved geometry is restored.
    static QSize initialSize(QSize available);

    Document* document() { return &doc_; }
    CanvasView* canvasView() const { return view_; }
    PreviewWidget* preview() const { return preview_; }
    QDockWidget* previewDock() const { return previewDock_; }
    PaletteWidget* paletteWidget() const { return palette_; }
    QDockWidget* paletteDock() const { return paletteDock_; }
    ToolOptions* toolOptions() const { return toolOptions_; }
    QDockWidget* toolOptionsDock() const { return toolOptionsDock_; }
    Toolbox* toolbox() const { return toolbox_; }
    QDockWidget* toolboxDock() const { return toolboxDock_; }
    GlyphBar* glyphBar() const { return glyphBar_; }
    QDockWidget* glyphBarDock() const { return glyphBarDock_; }
    LayersDock* layersWidget() const { return layers_; }
    QDockWidget* layersDock() const { return layersDock_; }
    // Every dock, in the Window menu's order.
    QList<QDockWidget*> docks() const;
    QLabel* glyphSetLabel() const { return glyphSetLabel_; }
    // The status bar's "CP437" or "UTF-8": the encoding Save writes an .ans
    // in (Document::textEncoding).
    QLabel* encodingLabel() const { return encodingLabel_; }
    // The status bar's "ANSI" or "IRC": the document's target
    // (Document::target), beside the encoding label.
    QLabel* targetLabel() const { return targetLabel_; }
    const CanvasRenderer& renderer() const { return renderer_; }
    ToolRegistry* tools() const { return tools_; }
    SelectTool* selectTool() const { return selectTool_; }
    LibraryDock* libraryWidget() const { return library_; }
    QDockWidget* libraryDock() const { return libraryDock_; }
    LintDock* lintWidget() const { return lint_; }
    QDockWidget* lintDock() const { return lintDock_; }
    IrcViewDock* ircViewWidget() const { return ircView_; }
    QDockWidget* ircViewDock() const { return ircViewDock_; }
    // The NomadNet View (PLAN §17): shown, and its toggle enabled, only
    // under Micron.
    NomadNetViewDock* nomadnetViewWidget() const { return nomadnetView_; }
    QDockWidget* nomadnetViewDock() const { return nomadnetViewDock_; }
    IrcMeter* ircMeter() const { return ircMeter_; }
    // The scroll area the canvas view is in.
    QScrollArea* canvasScroll() const { return scroll_; }
    GeneratorRunner* generatorRunner() const { return runner_; }
    // Whether the document's generators may run without asking: its project
    // was trusted this session (main_window_generators.cpp).
    bool generatorsTrusted() const { return generatorsTrusted_; }

    // The Library (main_window_library.cpp). Floats the stamp at `path` (a
    // .ans in the Library dock, or any stamp on disk) with its top-left at
    // `cell`, through the select tool's paste in transparent paste mode;
    // false and `error` if it can't be read.
    bool placeStamp(const std::filesystem::path& path, QPoint cell, QString* error);
    bool placeStamp(const QString& path, QPoint cell, QString* error);  // a UTF-8 path
    // Saves the selection (or the floating selection) as a stamp in the
    // user library and rescans the dock, at libraryPathFor(name, category):
    // into the folder of the user's collection the category names
    // (library::addStamp, #464), else at the top of the library. Refuses
    // to replace the stamp of that name already there unless `replace`. The
    // path written, or empty and `error`.
    // With `slice`, the stamp is resizable (a frame or band).
    QString saveSelectionToLibrary(const QString& name, const QString& category, const QStringList& tags,
                                   QString* error, bool replace = false,
                                   const std::optional<StampSlice>& slice = std::nullopt);
    // Saves the selection (or the floating selection) as a frame style in
    // the user library (#345 slice 3, library::writeFrameStyle, never over
    // another file), cut by the insets as frameStyleFromCells cuts it,
    // rescans the dock and picks the style in the Frame tool. The path
    // written, or empty and `error`.
    QString saveSelectionAsFrameStyle(const QString& name, int left, int right, int top, int bottom, bool fill,
                                      bool keepBackground, QString* error);
    // A Library text style (PLAN §12, §15). Double-clicking one applies it
    // to the active layer: its effects replace the layer's style, one undo
    // step through Document::setLayerProperties. It goes on the layers the
    // Layer Style dialog opens on (a live text, cells or pixels layer);
    // false, and `error`, on any other, for a style that needs iCE colours
    // while the document has them off, for one the layer can't hold or
    // draw, or when the layer has it already.
    bool applyTextStyle(const library::TextStyleEntry& entry, QString* error);
    // Dragging one onto the canvas makes a new live text layer in it at
    // `cell`, one undo step: the word "Text" in the Text tool's settings,
    // the Text tool made active with its cursor after the word, so typing
    // goes on from there. 0, and `error`, when it needs iCE colours that are
    // off or the styled text can't be drawn.
    LayerId newStyledText(const library::TextStyleEntry& entry, QPoint cell, QString* error);
    // The .ans a stamp called `name` is saved as in the user library
    // (library::stampPathFor), in the folder of the user's collection
    // called `category` if there is one: a stamp with another title is never
    // replaced. In a collection, a stamp holding the title anywhere in its
    // folder (one renamed in place) is the one returned, as
    // library::addStamp(replace) writes over it. `exists` says whether a
    // stamp of that name is there. Empty, with `error`, if the library
    // folder can't be listed or two folders go by the collection's name. The
    // QString is for showing; saving uses the native path.
    QString libraryPathFor(const QString& name, bool* exists = nullptr, QString* error = nullptr,
                           const QString& category = QString()) const;

    // File > Open Reference Image...: the picture at `path` as a new
    // reference layer (Document::addReferenceLayer) across the canvas width
    // at its own aspect, top-left on the canvas's, at 50% opacity: one undo
    // step, saved with the project. A picture that is not a PNG or JPEG is
    // kept as a PNG of it. False and `error` if it can't be read or kept.
    bool loadReferenceImage(const QString& path, QString* error);
    // Colours > Palette > From File...'s work once a file is picked: the
    // palette file's 16 colours (readPaletteFile) become the document's, one
    // undo step. False, and `error` says why, for a file it can't read.
    bool loadPaletteFile(const QString& path, QString* error);

    // Opens `path` without asking anything; false and `error` on failure.
    // A project (project::isProject, or a name ending in .bwp, or a
    // directory) opens as one, with its layers (main_window_project.cpp).
    // What opens goes first in the recent list (recent_files.h), as does
    // every file a save writes (Document::fileWritten).
    // An .ans is read as `encoding`, or with none as its bytes say
    // (Document::read); a project or an XBIN or BIN ignores it. A .txt is
    // read as `txt` says (Document::read); one read as IRC text opens
    // untitled under the IRC target, as a Micron page does.
    bool openFile(const QString& path, QString* error, std::optional<TextEncoding> encoding = {},
                  TxtAs txt = TxtAs::Sniff);
    // Starts over on a blank `size` canvas (in cells) with iCE colours
    // `ice`, without asking anything, as New does at the default size and
    // the start screen's New at the size it was given. False, and `error`,
    // for a size outside 1 x 1 to kMaxColumns x kMaxRows or one too large
    // to display, leaving the document as it was.
    bool newCanvas(QSize size, bool ice, QString* error);
    // Format > Canvas Size... once its dialog is accepted: the canvas made
    // `size` (in cells), the old one at `anchor` (Document::resizeCanvas),
    // the selection and cursor moving with the cells, without asking
    // anything. A floating selection is stamped first. False, and `error`,
    // for a size outside 1 x 1 to kMaxColumns x kMaxRows, layers too large
    // for a project or a canvas too large to display, leaving the document
    // as it was.
    bool resizeCanvas(QSize size, Anchor anchor, QString* error);
    // Format > Crop to Selection once chosen: the canvas made the selection's rectangle, without asking anything
    // (a floating selection is stamped first); the refusals are
    // resizeCanvas's. False, and `error`, when nothing is selected.
    bool cropCanvas(QString* error);
    // Format > Trim once chosen (Document::trim; a floating selection is
    // stamped first). False, and why in `why`, when nothing was trimmed.
    bool trimCanvas(QString* why);
    // File > Open Recent, filled from the recent list each time it opens.
    QMenu* openRecentMenu() const { return openRecentMenu_; }
    // Opens the Python scene at `path` as a new project, a generator layer
    // for each scene layer (scene_import.h), running the scene once for
    // each layer's cells, without asking anything; false and `error` on
    // failure. The project is untitled and unsaved, its generators trusted
    // (main_window_generators.cpp). The scene runs with `python`, or with
    // scene::findPython()'s when it is empty.
    bool openSceneFile(const QString& path, QString* error, const std::vector<std::string>& python = {});
    // Builds the Scene Starter's project for `options` (scene_starter.h)
    // behind a progress box, as openSceneFile does, and opens it as an
    // untitled document with nothing to save, asking nothing: its layers
    // all run the built-in prefab command. False and `error` on failure,
    // the open document left as it was.
    bool newSceneFile(const sceneStarter::Options& options, QString* error);
    // Layer > Add Generator Layer… once its directory is picked: reads the
    // generator in `dir` (generator::readDirectory), asks whether to run it
    // (the trust question, naming its command, every time: the program
    // comes from outside the project), runs it once on a copy of the
    // project (generator::add, the CLI's add-generator) and adds the layer
    // with its files above the active one as one undo step
    // (Document::addGeneratorLayer). Returns the new layer's id; 0 and
    // `error` when the directory can't be read or holds no generator, or
    // the run fails, leaving the document as it was; 0 and an empty
    // `error` when the question is answered No. A Yes runs this generator
    // once and leaves the project's trust as it was.
    LayerId addGeneratorFrom(const QString& dir, QString* error);
    // A Library smart prefab's entry placed: a generator layer named for the
    // entry whose generator.json is prefab::spec(its kind) and whose
    // params.json is its preset, with its top-left on `cell` (clamped to the
    // canvas) and the canvas's size, added above the active layer as
    // addGeneratorFrom adds one, one undo step, and run once. It skips the
    // trust question only when its command runs the CLI shipped with
    // Blockwright (generator::runsBundledPrefab); with no shipped CLI found
    // it is asked about as addGeneratorFrom asks. The active layer's cells
    // are never touched. Returns the new layer's id; 0 and `error` when a
    // generator is running, the preset is one the kind refuses
    // (prefab::checkPreset), the question is answered No or the run fails,
    // leaving the document as it was.
    LayerId addPrefabLayer(const library::PrefabEntry& entry, QPoint cell, QString* error);
    // addGeneratorFrom's run and add, for the generator's `files` named
    // `layerName`, its top-left on `at`.
    LayerId addGeneratorFiles(std::map<std::string, std::string> files, std::string layerName, QPoint at,
                              QString* error);
    // Opens the sample project at `path` (samples.h) as an untitled copy,
    // without asking anything: unmodified, off the recent list, its
    // generators not trusted. A flat .ans (a tutorial's starting file in
    // the help bundle) opens the same way. False and `error` on failure,
    // leaving the document as it was (main_window_samples.cpp).
    bool openSampleFile(const QString& path, QString* error);
    // The samples that came with the app (samples::bundledDir beside the real
    // binary), as Help > Samples and the start screen list them.
    static std::vector<samples::Sample> bundledSamples();
    // Help > Samples, filled from bundledSamples() each time it opens.
    QMenu* samplesMenu() const { return samplesMenu_; }
    // Help > Getting Started, Tutorials and Manual, the start screen's
    // Tutorials and Tool Options' "More in the manual" (#210): `page` (a
    // help page name, help_docs.h) in the help window when a help bundle is
    // installed, else on the website in the system's browser.
    void showHelpPage(const QString& page);
    // Where the help bundle is looked for: helpdocs::installedDir() until
    // set. The bundle is read again the next time a page is asked for.
    void setHelpDir(const QString& dir);
    // The help bundle, read from the help directory; invalid when none is
    // installed there.
    const helpdocs::Bundle& helpBundle();
    // The help window, once a page has opened in it; else null.
    HelpWindow* helpWindow() const { return helpWindow_; }
    // Saves to `path` without asking anything, in the document's form if
    // `path` is its file, else in the form the path asks for (fileFormFor):
    // a flat .ans (the layers flattened, project::toAnsi), a .bwp zip or a
    // project directory. A save that would lose data (glyphs written as '?'
    // in an .ans, or blink lost when the file was opened, see
    // Document::encode) is refused unless `allowLossy`. An .ans that can't
    // hold the whole document (Document::flatHoldsAll) leaves it unsaved:
    // from a project it is an export, and the project stays its file.
    // An .ans is written in `encoding`, or with none in the document's own
    // (Document::textEncoding).
    bool saveFile(const QString& path, QString* error, bool allowLossy = false,
                  std::optional<TextEncoding> encoding = {});
    // Writes the IRC lines the row meter measures to `path`, a floating
    // selection stamped first, as Save does. Refused, with `error`, if a
    // line is over the budget, unless `allowOverBudget`.
    bool exportIrcText(const QString& path, QString* error, bool allowOverBudget = false);
    // File > Export PNG...'s writer: the composite as renderDocument draws it
    // (what blockwright-cli render writes), false with `error` set on failure.
    bool exportPngImage(const QString& path, QString* error);
    // Writes the canvas as a Micron page (micron::encodeCanvas, in the
    // document's palette and iCE setting) to `path`, a floating selection
    // stamped first, as Save does.
    bool exportMicronText(const QString& path, QString* error, const micron::Options& opts = {});
    // Takes a snapshot of a project (Document::nextSnapshot) and adds it as
    // an undo step, without asking anything: its round, or 0 and `error` for
    // a flat file, no round left, or a lossy snapshot (glyphs written as
    // '?') unless `allowLossy`.
    int snapshot(QString* error, bool allowLossy = false);

    // Crash recovery (recovery.h, main_window_recovery.cpp). At launch:
    // offers each copy no running window owns, newest first, in a box with
    // Restore, Discard and Not Now; Restore stops there, the copies left
    // stay for the next launch. True when one was restored.
    bool offerRecovery();
    // Opens `orphan` as the document, unsaved, its save target the file it
    // was a copy of (none for an untitled one), writes the window's own copy
    // of it and only then discards the orphan. A save over that original
    // asks first when it has changed since the copy first named it. False and `error` when it
    // can't be read or displayed; the document and the orphan are then as
    // they were.
    bool restoreRecovery(recovery::Orphan& orphan, QString* error);
    // The window's recovery copy (recovery::Copy::file), empty while it has
    // none.
    QString recoveryFile() const { return recovery_.file(); }

public slots:
    // The menu actions, with dialogs.
    void newFile();
    void open();
    // Opens `path`, reporting a failure in a message box.
    void openInteractive(const QString& path, std::optional<TextEncoding> encoding = {}, TxtAs txt = TxtAs::Sniff);
    // What File > Open's prompts are parented to: the window, or while it is
    // still hidden at launch, the start screen up in its place (#294).
    QWidget* promptParent();
    // File > Reopen with Encoding: asks to save unsaved edits, then opens the
    // document's .ans again read as `encoding` (with none, as its bytes say).
    // Enabled only while the document is a flat .ans with a file, or the
    // untitled document a .txt opened as IRC text made (ircSource_), which
    // it reads again as an .ans in `encoding` (with none, as Open would).
    void reopenWithEncoding(std::optional<TextEncoding> encoding);
    // Opens a file the system asks for (FileOpenForwarder): asks to save
    // unsaved edits first, as File > Open does.
    void openRequested(const QString& path);
    // Help > Samples and the start screen: asks to save unsaved edits, then
    // openSampleFile, reporting a failure in a message box.
    void openSample(const QString& path);
    // File > Open Project Directory...: a directory picker.
    void openDirectory();
    // File > Start Screen...: asks to save unsaved edits, as New does, then
    // starts over on a new canvas with the start screen over it
    // (start_screen.h).
    void showStartScreen();
    // File > Open Scene...: a file picker, then the question whether to run
    // the scene, before openSceneFile.
    void openScene();
    // File > New from Scene...: the Scene Starter's dialog, then newSceneFile.
    // Refused while a generator runs; Cancel changes nothing.
    void newScene();
    // Layer > Add Generator Layer…: a directory picker, then
    // addGeneratorFrom, a failure in a warning box.
    void addGeneratorLayer();
    bool save();
    // Save As in the document's form: a directory picker for a project
    // directory, else the file dialog (.ans or .bwp, by its filter).
    bool saveAs();
    // File > Save As Project Directory... (Save As File... for a project
    // directory): Save As in the other kind of form.
    bool saveAsOtherForm();
    // File > Take Snapshot, asking before a lossy one.
    void takeSnapshot();
    void zoomIn();
    void zoomOut();
    void zoomReset();
    // File > SAUCE...: edits the record's text fields as one undo step.
    void editSauce();
    // Edit > Preferences...: the fonts folder, kept in the settings and
    // scanned into the document's fonts folder when it changes.
    void editPreferences();
    // View > iCE Colours and 9 px Letter Spacing, each one undo step. A 9 px
    // canvas too large to display is refused with a status message.
    void setIceColours(bool on);
    void setNinePx(bool on);
    // Selection > Save to Library...: asks for the name, category and tags.
    void saveToLibrary();
    // Selection > Save as Frame Style...: asks for the name and the insets.
    void saveFrameStyle();
    // The selected cells (or the floating ones) as Save to Library saves
    // them: a float lifted off a pixel layer as its pixels show.
    CellBlock selectionCells() const;
    // Layer > Layer Style…: opens the Layer Style dialog on the layer, if it
    // can hold a style (window-modal; OK sets the style, one undo step).
    void editLayerStyle(LayerId id);
    // Window > Reset Layout: every dock shown, docked where it starts.
    void resetLayout();
    // File > Export IRC Text..., asking before writing lines over the
    // budget, and View > IRC > Budget....
    void exportIrc();
    void editIrcBudget();
    // File > Export Micron...: asks whether to centre the piece and write a
    // cache header, then where to write the .mu.
    void exportMicron();
    // File > Export PNG...: asks for the file, then writes exportPngImage.
    void exportPng();

    // QMainWindow's, as the user's own sizes: a horizontal resize of a side
    // dock ends the default widths, and a vertical one the default heights
    // of its dock area, as dragging a separator does.
    void resizeDocks(const QList<QDockWidget*>& docks, const QList<int>& sizes, Qt::Orientation orientation);

protected:
    bool event(QEvent* e) override;
    bool eventFilter(QObject* watched, QEvent* e) override;
    void closeEvent(QCloseEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void createActions();
    // Whether the document is a flat .ans with a file, or the one a .txt
    // read as IRC text made (reopenWithEncoding).
    bool reopenable() const;
    // The file reopenWithEncoding reads: the document's, or ircSource_.
    QString reopenPath() const;
    // The encoding label and Reopen with Encoding follow the document.
    void updateEncoding();
    // Fills File > Open Recent from the recent list: each entry (a missing
    // one disabled) opens through openRequested.
    void fillRecentMenu();
    // Help > Samples (main_window_samples.cpp).
    void createSamplesMenu(QMenu* help);
    void fillSamplesMenu();
    // The iCE and letter-spacing toggles (main_window_format.cpp).
    void createFormatActions(QMenu* view);
    // Format > Canvas Size... and Format > Target (main_window_format.cpp).
    void createTargetActions(QMenu* format);
    // Format > Canvas Size...: the dialog, then resizeCanvas.
    void canvasSize();
    // Format > Crop to Selection: cropCanvas, refusals in a message box.
    void cropToSelection();
    // Format > Trim: trimCanvas, the outcome in the status bar.
    void trim();
    // The renderer and views take the canvas's new size (Document::canvasResized).
    void canvasResized();
    // The target label, Format > Target and the palette follow the
    // document's target.
    void updateTarget();
    // Ctrl+arrows: the pen's foreground or background one swatch on, over
    // the target's swatches (swatchCount), wrapping.
    void stepColour(bool foreground, int step);
    // Under the Micron target, the Micron colour dialog for the pen's
    // foreground or background (PLAN §17); the pen takes what it gives.
    void pickMicronColour(bool foreground);
    // Colours > Snap to Micron Colours (PLAN §17), Micron only
    void snapToMicronColours();
    void snapToIrc16Colours();
    // Colours > Palette, Edit Palette..., Fit to Palette and Remap
    // Colours... (#497, PLAN §8, Palettes).
    void createPaletteActions(QMenu* colours);
    void editPalette();
    void remapColours();
    void fitToPalette(const std::optional<Palette>& palette, const QString& name);
    // The renderer, the views and the palette dock take the document's
    // palette (Document::paletteChanged, and on open or new).
    void paletteChanged();
    // The renderer draws in the document's own font (an XBIN's), or the IBM
    // VGA one, on open, new and Document::fontChanged; a font whose cells
    // would make the canvas too large to display is left for the VGA one,
    // and the status bar says so. Returns whether the cell size changed.
    bool syncFont();
    // The renderer and the toggles follow the document's format.
    void formatChanged();
    void syncFormatActions();
    // File > Export IRC Text... and View > IRC (main_window_irc.cpp).
    void createIrcActions(QMenu* file, QMenu* view);
    void canvasReset();
    void updateTitle();
    void updateStatus();
    void updateGlyphSet();
    // Asks to save unsaved edits; false means cancel.
    bool maybeSave();
    // A dock editor with the focus (the Layers dock's rename editor, a Tool
    // Options line edit) writes its edit when it loses the focus. Takes the
    // focus from it now, so the edit lands while the document is here (#241).
    void commitFocusedEdit();
    bool saveInteractive(const QString& path, FileForm form, std::optional<TextEncoding> encoding = {});
    // Save As into the directory picked, or through the file dialog.
    bool saveAsDirectory();
    bool saveAsFile();
    // openFile for a project, and saveFile's write in `form`.
    bool openProject(const QString& path, QString* error);
    // Makes `p`, read from `path`, the document in `form`, once the
    // renderer has taken its composite: false and `error` when the canvas is
    // too large to display, the document then as it was.
    bool takeProject(project::Project p, const QString& path, FileForm form, QString* error);
    // The recovery timer and what restarts it (main_window_recovery.cpp).
    void createRecovery();
    // A change the copy doesn't hold yet: starts the timer unless running.
    void recoveryChanged();
    // True when a save to `path` should stop: it is the restored original,
    // changed since the copy first named it, and the user cancelled.
    bool restoredOriginalChanged(const QString& path);
    // The timer's end: writes the copy while the document is modified and
    // changed since the last one; a failure is a status-bar note and the
    // timer starts again.
    void writeRecovery();
    bool writeFile(const QString& path, FileForm form, QString* error, bool allowLossy,
                   std::optional<TextEncoding> encoding = {});
    // What a save to `path` in `form` would lose, for the warning: encode()
    // in the format `path` names (artFormatFor) for a flat file; for a
    // project, blink lost on open and the XBIN palette and font it can't keep.
    AnsiOutput saveLoss(const QString& path, FileForm form, std::optional<TextEncoding> encoding = {}) const;
    // File > Save As Project Directory... and Take Snapshot, after Save As.
    void createProjectActions(QMenu* file);
    void syncProjectActions();
    // The tools, selection, mirror, guides and reference image
    // (main_window_edit.cpp).
    void createEditingActions(QMenu* file, QMenu* edit, QMenu* view);
    // Layer > Reference Opacity, for the active reference layer
    // (main_window_edit.cpp).
    void createReferenceActions();
    // The Library dock and stamp drops on the canvas.
    void createLibrary();
    // The Toolbox, Tool Options, glyph bar, Lint and IRC View docks and the Window menu
    // (main_window_docks.cpp), after the tools and the Library.
    void createDocks();
    // The window's size and dock layout, kept in the settings between runs.
    void saveLayout() const;
    void restoreLayout();
    // The default widths and heights, followed from now on (PLAN §11).
    void applyDefaultDockSizes();
    void applyDefaultDockWidths();
    // Each followed dock area's default heights: in a side column the
    // Toolbox, palette, preview, Layers and Lint at their targets and Tool
    // Options or the Library taking the rest; the glyph bar at its hint.
    void applyDefaultDockHeights();
    // A restored layout's widths, its columns shrunk in proportion to their
    // widths where the canvas would fall under its floor (#244).
    void clampRestoredDockWidths();
    void endRestoredDockWidthClamp();
    // Sizes the side columns that have an open dock and lays them out.
    void resizeDockColumns(int leftWidth, int rightWidth);
    // How the side columns give width back to the canvas: the defaults' left
    // column above 256 first, or both in proportion to their widths.
    enum class ColumnShrink { DefaultOrder, Proportional };
    // Shrinks the side columns as far as the canvas viewport needs to keep
    // its floor, never below their minimums; if even the minimums can't
    // leave it, both go to their minimums.
    void keepCanvasFloor(ColumnShrink shrink);
    // The user sized a column: the defaults stop following the window.
    void keepDockWidths();
    // Applies the followed defaults again once the layout has caught up
    // with a dock opening or closing.
    void queueDefaultDockSizes();
    // The open, docked docks in `area` that aren't a tab behind another,
    // top first.
    QList<QDockWidget*> dockStack(Qt::DockWidgetArea area) const;
    QList<int> dockHeights(Qt::DockWidgetArea area) const;
    // The dock area whose heights a separator at `pos` moves: a side column
    // for one between two of its docks, the bottom for the glyph bar's.
    Qt::DockWidgetArea heightSeparatorArea(QPoint pos) const;
    // A side column's measure: its first open, docked dock that isn't a tab
    // behind another, or null when it has none. A closed dock, or a tab
    // behind another, keeps a stale width Qt no longer lays out.
    QDockWidget* columnDock(Qt::DockWidgetArea area) const;
    // The widest minimum of the docks open in a side column.
    int columnMinimum(Qt::DockWidgetArea area) const;
    // The left and right columns' widths, 0 for a column with no open dock.
    QSize dockColumnWidths() const;
    bool defaultDockWidthsPending_ = true;
    // A restored layout's columns keep the canvas's floor from the first
    // show until the window is on screen (the window manager can size it
    // until then), at the widths they were saved with.
    bool clampRestoredDockWidths_ = false;
    QSize restoredColumns_;
    // The default widths follow window sizing and docks opening and closing
    // until the user sizes a column (PLAN §11).
    bool followDefaultDockWidths_ = false;
    bool dockColumnChangePending_ = false;
    // The dock areas whose default heights follow the window and docks
    // opening and closing, until the user sizes a dock in them.
    Qt::DockWidgetAreas followDefaultDockHeights_;
    bool dockHeightChangePending_ = false;
    // A left press on a separator, until its release, and the dock area
    // whose heights it moves.
    bool separatorDrag_ = false;
    Qt::DockWidgetArea separatorArea_ = Qt::NoDockWidgetArea;
    // Generator runs, after the trust check (main_window_generators.cpp).
    void createGenerators();
    // Asks, the first time in the session for a project, whether its
    // generators may run (layer `id`'s command shown); true if they may.
    bool trustGenerators(LayerId id);
    // The question trustGenerators and openScene ask: `question`, then
    // `why` and the command that runs. True for Yes.
    bool askToRun(const QString& question, const QString& why, const QString& command);
    // True without a question when the program a bundled prefab spec runs is
    // the shipped CLI; otherwise asks about the PATH program.
    bool askToRunBundledPrefab(const QString& question, const generator::Spec& spec);

#ifdef BW_MCP
    // Agents (main_window_agent.cpp): the live link for an AI agent, off
    // until Edit > Allow AI Agents to Connect.
    void createAgentLink();
    void setAgentsAllowed(bool on);
    void showAgents();
    QString agentEditProblem() const;
    QString agentSave();
#endif

    // renderer_ points into doc_'s canvas, so it is declared after it and
    // destroyed first; the child widgets that point to either are destroyed
    // after both (~MainWindow).
    Document doc_;
    AtlasRenderer renderer_;
    // A copy of the font syncFont gave the renderer, whose bits it draws from.
    std::unique_ptr<FileFont> fileFont_;
    QScrollArea* scroll_ = nullptr;
    CanvasView* view_ = nullptr;
    IrcMeter* ircMeter_ = nullptr;
    PreviewWidget* preview_ = nullptr;
    QDockWidget* previewDock_ = nullptr;
    PaletteWidget* palette_ = nullptr;
    QDockWidget* paletteDock_ = nullptr;
    QWidget* formatBar_ = nullptr;
    std::array<QAction*, 3> formatActions_{};  // bold, italic, underline
    std::uint8_t formatBit(const QAction* a) const;
    ToolOptions* toolOptions_ = nullptr;
    QDockWidget* toolOptionsDock_ = nullptr;
    Toolbox* toolbox_ = nullptr;
    QDockWidget* toolboxDock_ = nullptr;
    GlyphBar* glyphBar_ = nullptr;
    QDockWidget* glyphBarDock_ = nullptr;
    LayersDock* layers_ = nullptr;
    QDockWidget* layersDock_ = nullptr;
    QMenu* layerMenu_ = nullptr;
    QMenu* windowMenu_ = nullptr;
    QMenu* openRecentMenu_ = nullptr;
    QMenu* samplesMenu_ = nullptr;
    QString helpDir_;
    std::optional<helpdocs::Bundle> helpBundle_;  // read on first use
    HelpWindow* helpWindow_ = nullptr;
    QHash<QString, QAction*> toolActions_;  // the Tools menu's, by tool id
    LibraryDock* library_ = nullptr;
    QDockWidget* libraryDock_ = nullptr;
    LintDock* lint_ = nullptr;
    QDockWidget* lintDock_ = nullptr;
    IrcViewDock* ircView_ = nullptr;
    QDockWidget* ircViewDock_ = nullptr;
    NomadNetViewDock* nomadnetView_ = nullptr;
    QDockWidget* nomadnetViewDock_ = nullptr;
    // Whether the NomadNet View is to be shown when the target is Micron: as
    // it was when the document last left Micron (closed or not), true at
    // first and after Reset Layout.
    bool nomadnetViewWanted_ = true;
    QLabel* status_ = nullptr;
    ToolRegistry* tools_ = nullptr;
    SelectTool* selectTool_ = nullptr;
    QLabel* glyphSetLabel_ = nullptr;
    QLabel* encodingLabel_ = nullptr;
    QLabel* targetLabel_ = nullptr;
#ifdef BW_MCP
    QLabel* agentLabel_ = nullptr;
    QAction* allowAgents_ = nullptr;
    AgentLink* agentLink_ = nullptr;
#endif
    QAction* ansiTargetAction_ = nullptr;
    QAction* ircTargetAction_ = nullptr;
    QAction* micronTargetAction_ = nullptr;
    QAction* ircColours16Action_ = nullptr;
    QAction* pickForegroundAction_ = nullptr;
    QAction* pickBackgroundAction_ = nullptr;
    QAction* snapMicronAction_ = nullptr;
    QAction* snapIrc16Action_ = nullptr;
    QMenu* reopenMenu_ = nullptr;
    // The .txt the untitled document was read from as IRC text, for Reopen
    // with Encoding; empty for any other document (cleared on reset).
    QString ircSource_;
    recovery::Copy recovery_;
    QTimer* recoveryTimer_ = nullptr;
    bool recoveryStale_ = false;  // changed since the copy was written
    // After a restore: the original the copy was of and how it was when the
    // copy first named it. A save over it while it differs asks first;
    // cleared by a save to it and by any other document.
    QString restoredPath_;
    std::optional<recovery::Stamp> restoredStamp_;
    QList<QAction*> glyphSetActions_;
    QAction* iceAction_ = nullptr;
    QAction* cropAction_ = nullptr;
    QAction* ninePxAction_ = nullptr;
    QAction* otherFormAction_ = nullptr;
    QAction* snapshotAction_ = nullptr;
    GeneratorRunner* runner_ = nullptr;
    QSet<QString> trustedProjects_;  // canonical paths
    bool generatorsTrusted_ = false;
    bool trustFromPath_ = false;  // reset: pathChanged decides from trustedProjects_
};

} // namespace bw
