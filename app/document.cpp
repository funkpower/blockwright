#include "document.h"
#include "font_scanner.h"
#include "region.h"

#include "blockwright/halfblock.h"
#include "blockwright/irc_read.h"
#include "blockwright/merge.h"
#include "blockwright/micron.h"
#include "blockwright/regular_file.h"
#include "blockwright/render.h"
#include "blockwright/style_draw.h"
#include "blockwright/text.h"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QScopedValueRollback>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <utility>
#include <vector>

namespace bw {

namespace {

AnsiDocument blank() {
    AnsiDocument d;
    d.canvas = Canvas(Canvas::kDefaultWidth, Canvas::kDefaultHeight);
    return d;
}

std::filesystem::path fspath(const QString& s) {
    return std::filesystem::path(QFile::encodeName(s).toStdString());
}

// The canvas cells whose composite a layer edit can change: each changed
// cell on the canvas and the cells either side of it, as the pair beside a
// cell shows or doesn't (PLAN §16). Row by row, each once.
std::vector<std::pair<int, int>> compositeCellsOf(const CellEdit& layerEdit, const Layer& layer, const Canvas& canvas) {
    std::vector<std::pair<int, int>> cells;  // (y, x)
    cells.reserve(layerEdit.changes.size() * 3);
    for (const CellChange& c : layerEdit.changes) {
        const int x = c.x + layer.props.x, y = c.y + layer.props.y;
        for (int dx = -1; dx <= 1; ++dx)
            if (canvas.contains(x + dx, y))
                cells.emplace_back(y, x + dx);
    }
    std::sort(cells.begin(), cells.end());
    cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
    return cells;
}

} // namespace

FileForm fileFormFor(const QString& path) {
    const QFileInfo fi(path);
    if (fi.isDir())
        return FileForm::ProjectDirectory;
    if (fi.suffix().compare(QLatin1String("bwp"), Qt::CaseInsensitive) == 0)
        return FileForm::ProjectZip;
    return FileForm::Ansi;
}

// About how many bytes a step's payload holds (UndoStep::bytes, PLAN §4
// Undo): cells, cell deltas and text. A reference picture's bytes are
// shared with the layer, so they don't count.
std::int64_t cellBytes(const Canvas& c) {
    return std::int64_t(c.width()) * c.height() * std::int64_t(sizeof(Cell));
}

std::int64_t editBytes(const CellEdit& e) {
    return std::int64_t(e.changes.capacity()) * std::int64_t(sizeof(CellChange));
}

std::int64_t propsBytes(const LayerProperties& p) {
    std::int64_t n = std::int64_t(sizeof(LayerProperties) + p.name.size());
    if (p.text)
        n += std::int64_t(p.text->text.size() * sizeof(char32_t));
    return n;
}

std::int64_t propsEditBytes(const LayerPropsEdit& e) {
    return propsBytes(e.before) + propsBytes(e.after) + (e.cellsBefore ? cellBytes(*e.cellsBefore) : 0) +
           (e.cellsAfter ? cellBytes(*e.cellsAfter) : 0);
}

std::int64_t layerBytes(const Layer& l) { return propsBytes(l.props) + cellBytes(l.cells); }

// One edit on the stack: a layer's cell delta, in its own cells.
// UndoStack::push calls redo() at once, so pushing is what applies the
// edit.
class LayerEditCommand : public UndoStep {
public:
    LayerEditCommand(Document* doc, LayerId id, CellEdit edit, Cursor before, Cursor after)
        : UndoStep(Document::tr("Edit")), doc_(doc), id_(id), edit_(std::move(edit)), before_(before),
          after_(after) {}

    void redo() override {
        doc_->applyLayerEdit(id_, edit_, false);
        emit doc_->cursorRequested(after_);
    }
    void undo() override {
        doc_->applyLayerEdit(id_, edit_, true);
        emit doc_->cursorRequested(before_);
    }
    std::int64_t bytes() const override { return editBytes(edit_); }

private:
    Document* doc_;
    LayerId id_;
    CellEdit edit_;
    Cursor before_, after_;
};

// Adding, deleting or moving a layer. The layer keeps its id through undo
// and redo, so the edits on the stack that name it still find it.
class LayerStackCommand : public UndoStep {
public:
    enum class Op { Add, Remove, Move };

    // Add `layer` (id 0) at `index` and make it active.
    static LayerStackCommand* add(Document* doc, Layer layer, std::size_t index, const QString& text) {
        auto* c = new LayerStackCommand(doc, Op::Add, text);
        c->layer_ = std::move(layer);
        c->index_ = index;
        c->activeBefore_ = doc->activeLayer();
        return c;
    }
    // Delete layer `id`; `activeAfter` is active once it has gone.
    static LayerStackCommand* remove(Document* doc, LayerId id, LayerId activeAfter, const QString& text) {
        auto* c = new LayerStackCommand(doc, Op::Remove, text);
        c->layer_.props.id = id;
        c->index_ = *doc->layers().indexOf(id);
        c->activeBefore_ = doc->activeLayer();
        c->activeAfter_ = activeAfter;
        return c;
    }
    static LayerStackCommand* move(Document* doc, LayerId id, std::size_t to, const QString& text) {
        auto* c = new LayerStackCommand(doc, Op::Move, text);
        c->layer_.props.id = id;
        c->from_ = *doc->layers().indexOf(id);
        c->index_ = to;
        return c;
    }

    // Add also puts `files` (project paths to bytes) in the project's kept
    // files, before the layer goes in, and takes them out after it has gone:
    // a generator layer's scripts/<id>/ (addGeneratorLayer).
    void keepFiles(std::map<std::string, std::string> files) { files_ = std::move(files); }

    LayerId layerId() const { return layer_.props.id; }
    bool adds(LayerId id) const { return op_ == Op::Add && layer_.props.id == id; }

    void redo() override {
        switch (op_) {
        case Op::Add: {
            for (const auto& [path, bytes] : files_)
                doc_->extras_.files[path] = bytes;
            const LayerId id = doc_->insertLayer(layer_, index_);
            layer_.props.id = id;
            doc_->makeActive(id);
            break;
        }
        case Op::Remove: {
            const LayerId id = layer_.props.id;
            layer_ = doc_->takeLayer(id);
            doc_->makeActive(activeAfter_);
            break;
        }
        case Op::Move: doc_->placeLayer(layer_.props.id, index_); break;
        }
    }
    void undo() override {
        switch (op_) {
        case Op::Add:
            layer_ = doc_->takeLayer(layer_.props.id);
            doc_->makeActive(activeBefore_);
            for (const auto& [path, bytes] : files_)
                doc_->extras_.files.erase(path);
            break;
        case Op::Remove:
            doc_->insertLayer(layer_, index_);
            doc_->makeActive(activeBefore_);
            break;
        case Op::Move: doc_->placeLayer(layer_.props.id, from_); break;
        }
    }
    std::int64_t bytes() const override {
        std::int64_t n = layerBytes(layer_);
        for (const auto& [path, data] : files_)
            n += std::int64_t(path.size() + data.size());
        return n;
    }

private:
    LayerStackCommand(Document* doc, Op op, const QString& text) : UndoStep(text), doc_(doc), op_(op) {}

    Document* doc_;
    Op op_;
    // The layer (Add, and Remove once done) or just its id (Move).
    Layer layer_;
    std::map<std::string, std::string> files_;
    std::size_t index_ = 0, from_ = 0;
    LayerId activeBefore_ = 0, activeAfter_ = 0;
};

// A layer's properties (name, visibility, alpha lock, a text source),
// before and after. The keystrokes of one run of typing fold into one step
// (mergeEdits).
//
// On a generator layer the step can also carry its generator's params.json
// and cells, before and after (Document::setGeneratorParam): a run landing
// later amends the cells after, so redo gives back what it drew.
class LayerPropsCommand : public UndoStep {
public:
    struct GeneratorStep {
        std::uint64_t serial = 0;
        std::optional<std::string> paramsBefore, paramsAfter;
        Canvas cellsBefore{0, 0}, cellsAfter{0, 0};
    };

    LayerPropsCommand(Document* doc, LayerPropsEdit edit, const QString& text,
                      std::optional<GeneratorStep> generator = std::nullopt)
        : UndoStep(text), doc_(doc), edit_(std::move(edit)), generator_(std::move(generator)) {}

    void redo() override {
        doc_->putProperties(edit_, false);
        if (generator_)
            doc_->putGenerator(edit_.id, generator_->paramsAfter, generator_->cellsAfter);
    }
    void undo() override {
        doc_->putProperties(edit_, true);
        if (generator_)
            doc_->putGenerator(edit_.id, generator_->paramsBefore, generator_->cellsBefore);
    }

    LayerId layerId() const { return edit_.id; }
    int id() const override { return edit_.typingRun ? kTypingId : -1; }
    bool mergeWith(const QUndoCommand* other) override {
        return mergeEdits(edit_, static_cast<const LayerPropsCommand*>(other)->edit_);
    }
    const std::optional<GeneratorStep>& generator() const { return generator_; }
    std::int64_t bytes() const override {
        std::int64_t n = propsEditBytes(edit_);
        if (generator_)
            n += std::int64_t(generator_->paramsBefore.value_or(std::string()).size() +
                              generator_->paramsAfter.value_or(std::string()).size()) +
                 cellBytes(generator_->cellsBefore) + cellBytes(generator_->cellsAfter);
        return n;
    }
    void setCellsAfter(Canvas cells) { generator_->cellsAfter = std::move(cells); }

private:
    static constexpr int kTypingId = 0x5459;  // "TY"
    Document* doc_;
    LayerPropsEdit edit_;
    std::optional<GeneratorStep> generator_;
};

// Layer > Merge Down: the upper layer deleted and the lower one given the
// merged properties and cells, one step and one change of the composite
// (Document::putMergeDown). Redo leaves the lower layer active; undo puts
// back the layer that was active before.
class MergeDownCommand : public UndoStep {
public:
    MergeDownCommand(Document* doc, LayerId upper, LayerPropsEdit lower, const QString& text)
        : UndoStep(text), doc_(doc), lower_(std::move(lower)), index_(*doc->layers().indexOf(upper)),
          activeBefore_(doc->activeLayer()) {
        upper_.props.id = upper;
    }

    void redo() override { doc_->putMergeDown(upper_, index_, lower_, lower_.id, false); }
    void undo() override { doc_->putMergeDown(upper_, index_, lower_, activeBefore_, true); }
    // Whether the step merges this layer, or merges into it.
    bool merges(LayerId id) const { return upper_.props.id == id || lower_.id == id; }
    std::int64_t bytes() const override { return layerBytes(upper_) + propsEditBytes(lower_); }

private:
    Document* doc_;
    // The upper layer once taken out (redo), its id otherwise.
    Layer upper_;
    LayerPropsEdit lower_;
    std::size_t index_;
    LayerId activeBefore_;
};

// A step that does nothing and leaves the stack when undone: pushed where
// the undo stack stands, it drops every step after it, and its undo then
// takes it away too, so nothing is left to redo (Document::dropNewTextLayer).
class DropRedoCommand : public QUndoCommand {
public:
    void redo() override {}
    void undo() override { setObsolete(true); }
};

// A snapshot added to the project's snapshots; undo takes it off.
class SnapshotCommand : public UndoStep {
public:
    SnapshotCommand(Document* doc, project::Snapshot snapshot)
        : UndoStep(Document::tr("Snapshot r%1").arg(snapshot.round)), doc_(doc), snapshot_(std::move(snapshot)) {}

    // A flat file keeps no snapshots: one redone after a save made the
    // document an .ans (#115) is dropped from the stack instead.
    void redo() override {
        if (doc_->form_ == FileForm::Ansi) {
            setObsolete(true);
            return;
        }
        doc_->extras_.snapshots.push_back(snapshot_);
    }
    // Snapshots change only through these commands and open/new (which
    // clear the stack), so the one to take off is the last.
    void undo() override {
        auto& v = doc_->extras_.snapshots;
        if (!v.empty() && v.back() == snapshot_)
            v.pop_back();
    }
    std::int64_t bytes() const override { return std::int64_t(snapshot_.ans.size()); }

private:
    Document* doc_;
    project::Snapshot snapshot_;
};

// A change of the project's IRC budget.
class IrcBudgetCommand : public QUndoCommand {
public:
    IrcBudgetCommand(Document* doc, project::IrcBudget before, project::IrcBudget after)
        : QUndoCommand(Document::tr("IRC Budget")), doc_(doc), before_(std::move(before)), after_(std::move(after)) {}

    void redo() override { doc_->applyIrcBudget(after_); }
    void undo() override { doc_->applyIrcBudget(before_); }

private:
    Document* doc_;
    project::IrcBudget before_, after_;
};

// A change of the document's target.
class TargetCommand : public QUndoCommand {
public:
    TargetCommand(Document* doc, Target before, Target after)
        : QUndoCommand(Document::tr("Target")), doc_(doc), before_(before), after_(after) {}

    void redo() override { doc_->applyTarget(after_); }
    void undo() override { doc_->applyTarget(before_); }

private:
    Document* doc_;
    Target before_, after_;
};

class IrcColoursCommand : public QUndoCommand {
public:
    IrcColoursCommand(Document* doc, IrcColours before, IrcColours after)
        : QUndoCommand(Document::tr("IRC Colours")), doc_(doc), before_(before), after_(after) {}

    void redo() override { doc_->applyIrcColours(after_); }
    void undo() override { doc_->applyIrcColours(before_); }

private:
    Document* doc_;
    IrcColours before_, after_;
};

// One format change (SAUCE, iCE, letter spacing) on the stack. An iCE
// toggle also redraws each live text layer's style (iceEdit), its cells
// before and after kept, so undo and redo put back exactly what was shown.
class FormatCommand : public UndoStep {
public:
    FormatCommand(Document* doc, DocumentFormat before, DocumentFormat after, const QString& text,
                  std::vector<LayerPropsEdit> restyles = {})
        : UndoStep(text), doc_(doc), before_(std::move(before)), after_(std::move(after)),
          restyles_(std::move(restyles)) {}

    void redo() override {
        doc_->applyFormat(after_);
        for (const LayerPropsEdit& e : restyles_)
            doc_->putProperties(e, false);
    }
    void undo() override {
        doc_->applyFormat(before_);
        for (auto it = restyles_.rbegin(); it != restyles_.rend(); ++it)
            doc_->putProperties(*it, true);
    }
    std::int64_t bytes() const override {
        std::int64_t n = 0;
        for (const LayerPropsEdit& e : restyles_)
            n += propsEditBytes(e);
        return n;
    }

private:
    Document* doc_;
    DocumentFormat before_, after_;
    std::vector<LayerPropsEdit> restyles_;
};

// A palette change, a remap or both (PLAN §8, Palettes): the palette before
// and after, and each layer's cell delta in its own cells.
class PaletteCommand : public UndoStep {
public:
    PaletteCommand(Document* doc, const QString& text, std::optional<Palette> before, std::optional<Palette> after,
                   std::vector<std::pair<LayerId, CellEdit>> edits, std::vector<LayerPropsEdit> styles = {})
        : UndoStep(text), doc_(doc), before_(before), after_(after), edits_(std::move(edits)),
          styles_(std::move(styles)) {}

    void redo() override {
        if (before_ != after_)
            doc_->applyPalette(after_);
        for (const auto& [id, e] : edits_)
            doc_->applyLayerEdit(id, e, false);
        for (const LayerPropsEdit& e : styles_)
            doc_->putProperties(e, false);
    }
    void undo() override {
        for (auto it = styles_.rbegin(); it != styles_.rend(); ++it)
            doc_->putProperties(*it, true);
        for (auto it = edits_.rbegin(); it != edits_.rend(); ++it)
            doc_->applyLayerEdit(it->first, it->second, true);
        if (before_ != after_)
            doc_->applyPalette(before_);
    }
    std::int64_t bytes() const override {
        std::int64_t n = 0;
        for (const auto& [id, e] : edits_)
            n += editBytes(e);
        for (const LayerPropsEdit& e : styles_)
            n += propsEditBytes(e);
        return n;
    }

private:
    Document* doc_;
    std::optional<Palette> before_, after_;
    std::vector<std::pair<LayerId, CellEdit>> edits_;
    // the layers' styles a fit maps (remapStyles)
    std::vector<LayerPropsEdit> styles_;
};

// Canvas Size (PLAN §5): the stack before the step, which undo puts back
// whole, so every layer's cells, offset and reference picture come back
// exactly; redo works the step out again from it (bw::resizeCanvas is
// deterministic), with the cell width it was first done at.
class CanvasSizeCommand : public UndoStep {
public:
    CanvasSizeCommand(const QString& text, Document* doc, LayerStack before, int width, int height, CellShift shift,
                      int cellWidth, Selection selectionBefore, Selection selectionAfter, Cursor cursorBefore,
                      Cursor cursorAfter)
        : UndoStep(text), doc_(doc), before_(std::move(before)), width_(width),
          height_(height), shift_(shift), cellWidth_(cellWidth), selectionBefore_(selectionBefore),
          selectionAfter_(selectionAfter), cursorBefore_(cursorBefore), cursorAfter_(cursorAfter) {}

    void redo() override {
        doc_->applyCanvasSize(resizeCanvas(before_, width_, height_, shift_, cellWidth_), selectionAfter_,
                              cursorAfter_);
    }
    void undo() override { doc_->applyCanvasSize(before_, selectionBefore_, cursorBefore_); }
    std::int64_t bytes() const override {
        std::int64_t n = 0;
        for (const Layer& l : before_.layers())
            n += layerBytes(l);
        return n;
    }

private:
    Document* doc_;
    LayerStack before_;
    int width_, height_;
    CellShift shift_;
    int cellWidth_;
    Selection selectionBefore_, selectionAfter_;
    Cursor cursorBefore_, cursorAfter_;
};

// An agent's edit: the two sides' differing layers, whole.
class ContentCommand : public UndoStep {
public:
    ContentCommand(const QString& text, Document* doc, Document::Content before, Document::Content after,
                   std::uint64_t step)
        : UndoStep(text), doc_(doc), before_(std::move(before)), after_(std::move(after)), step_(step) {}

    void redo() override { doc_->applyContent(after_); }
    void undo() override { doc_->applyContent(before_); }
    std::int64_t bytes() const override {
        std::int64_t n = 0;
        for (const Document::Content* c : {&before_, &after_})
            for (const auto& [id, l] : c->layers)
                n += layerBytes(l);
        return n;
    }
    std::uint64_t step() const { return step_; }

private:
    Document* doc_;
    Document::Content before_, after_;
    std::uint64_t step_;
};

Document::Document(QObject* parent) : QObject(parent), doc_(blank()) {
    resetLayers(LayerStack::fromCanvas(doc_.canvas));
    connect(&undo_, &UndoStack::cleanChanged, this, [this](bool clean) { setModified(!clean); });
    connect(&undo_, &UndoStack::indexChanged, this, [this] { ++undoMoves_; });
}

bool Document::load(const QString& path, QString* error) {
    AnsiDocument doc;
    if (!read(path, &doc, error))
        return false;
    replace(std::move(doc), path);
    return true;
}

QString Document::readError(const RegularFileError& e) {
    switch (e.reason) {
    case RegularFileError::Reason::NotRegular:
        if (e.kind == "a directory")
            return tr("it is a directory");
        if (e.kind == "not a regular file")
            return tr("it is not a regular file");
        return tr("it is %1, not a regular file").arg(QString::fromStdString(e.kind));
    case RegularFileError::Reason::TooLarge:
        return tr("it is over %1 MiB").arg(project::kMaxEntryBytes >> 20);
    case RegularFileError::Reason::Missing:
    case RegularFileError::Reason::Unreadable:
        break;
    }
    // what QFile said before: the system's words; the caller adds the path
    return QString::fromLocal8Bit(e.systemMessage());
}

bool Document::read(const QString& path, AnsiDocument* out, QString* error, std::optional<TextEncoding> encoding,
                    TxtAs txt, bool* readIrc) {
    if (readIrc)
        *readIrc = false;
    // Through the opened handle (readRegular), not QFile, whose open of a
    // FIFO blocks until a writer comes: a FIFO, device or socket at the path
    // is refused at once. At most what a project's art entry may hold.
    std::string data;
    try {
        data = readRegular(fspath(path), project::kMaxEntryBytes);
    } catch (const RegularFileError& e) {
        *error = Document::readError(e);
        return false;
    }
    const std::string name = QFile::encodeName(path).toStdString();
    // IRC text is read for the IRC filter, or for a .txt or .irc that holds
    // mIRC codes or nothing but blank lines (what File > Export IRC Text
    // writes for a blank canvas); an empty .ans is still refused
    const std::string_view bytes(data);
    // A .irc is IRC text unless it holds an ANSI escape (`ESC [`); a .txt only
    // when it holds mIRC codes or nothing but blank lines.
    const bool sniffIrc = irc::isDotIrcName(name) ? bytes.find("\x1b[") == std::string_view::npos
                                                  : (irc::looksLikeIrcText(bytes) || irc::isBlankIrcText(bytes));
    const bool asIrc = txt == TxtAs::Irc || (txt == TxtAs::Sniff && !encoding && irc::isIrcTextName(name) && sniffIrc);
    if (data.empty() && !asIrc) {
        *error = tr("the file is empty");
        return false;
    }
    try {
        // a Micron page is UTF-8 whatever `encoding` says, as NomadNet reads it
        if (micron::isPage(name)) {
            *out = micron::parse(bytes);
        } else if (asIrc) {
            // IRC text is UTF-8, as a client reads it; a .txt or .irc without mIRC
            // codes, with an ANSI escape or with bytes that aren't UTF-8 is
            // read as an .ans below
            *out = irc::readIrcText(bytes);
            if (readIrc)
                *readIrc = true;
        } else {
            ParseOptions options;
            options.encoding = encoding;
            *out = parseArt(bytes, artFormatOf(name, bytes), options);
        }
    } catch (const AnsiError& e) {
        *error = QString::fromStdString(e.what());
        return false;
    }
    // A file without iCE colours can still hold bright backgrounds (SGR
    // 100-107, 24-bit colours): open it with them on, as writeAnsi writes it
    // and the CLI renders it, and its blinking cells as writeAnsi writes them
    // then, marked as lost. `cli shade` opens files the same way.
    openAsEditor(*out);
    return true;
}

bool Document::readProject(const QString& path, project::Project* out, QString* error, project::ReadNotes* notes) {
    try {
        *out = project::read(fspath(path), notes);
    } catch (const std::exception& e) {
        *error = QString::fromStdString(e.what());
        return false;
    }
    return true;
}

void Document::replace(project::Project p, const QString& path, FileForm form) {
    undo_.clear();
    doc_ = AnsiDocument{};
    doc_.ice = p.ice;
    doc_.sauce = std::move(p.sauce);
    doc_.encoding = p.ansEncoding;
    doc_.palette = p.palette;
    resetLayers(std::move(p.layers));
    extras_ = {std::move(p.ircBudget), std::move(p.notes), std::move(p.snapshots), std::move(p.files),
               std::move(p.fonts), p.target, p.ircColours, p.light};
    countLostBlink_ = false;
    path_ = path;
    form_ = form;
    emit reset();
    emit lightChanged(extras_.light);
    emit layersChanged();
    emit activeLayerChanged(active_);
    emit pathChanged(path_);
    emit encodingChanged();
    setModified(false);
}

void Document::markUnsaved() {
    undo_.resetClean();
    setModified(true);
}

project::Project Document::project() const {
    project::Project p;
    p.layers = stack_;
    p.ice = doc_.ice;
    p.sauce = doc_.sauce;
    p.ircBudget = extras_.ircBudget;
    p.notes = extras_.notes;
    p.snapshots = extras_.snapshots;
    p.files = extras_.files;
    p.fonts = extras_.fonts;
    p.target = extras_.target;
    p.ircColours = extras_.ircColours;
    p.light = extras_.light;
    p.ansEncoding = doc_.encoding;
    if (customPalette(doc_))
        p.palette = doc_.palette;
    return p;
}

AnsiOutput Document::encode(ArtFormat format, std::optional<TextEncoding> encoding) const {
    project::Project p;
    p.layers = stack_;
    p.ice = doc_.ice;
    p.sauce = doc_.sauce;
    AnsiDocument flat = project::toAnsi(p);
    flat.palette = doc_.palette;
    flat.font = doc_.font;
    AnsiOutput out = writeArt(flat, format, encoding.value_or(doc_.encoding));
    out.blinkDropped += lostBlinkOnOpen();
    return out;
}

int Document::lostBlinkOnOpen() const {
    return countLostBlink_ ? lostBlinkCount(doc_) : 0;
}

bool Document::nextSnapshot(project::Snapshot* snapshot, AnsiOutput* out, QString* error) const {
    project::Project p;
    p.layers = stack_;
    p.ice = doc_.ice;
    p.sauce = doc_.sauce;
    p.ansEncoding = doc_.encoding;
    p.snapshots = extras_.snapshots;
    try {
        *out = project::takeSnapshot(p);
    } catch (const std::exception& e) {
        *error = QString::fromStdString(e.what());
        return false;
    }
    *snapshot = std::move(p.snapshots.back());
    return true;
}

void Document::addSnapshot(project::Snapshot snapshot) {
    emit commandAboutToPush();
    undo_.push(new SnapshotCommand(this, std::move(snapshot)));
}

bool Document::setPalette(std::optional<Palette> palette, const QString& text) {
    if (palette == kPalette)
        palette.reset();
    if (palette == doc_.palette)
        return false;
    emit layersAboutToChange();
    emit commandAboutToPush();
    undo_.push(new PaletteCommand(this, text, doc_.palette, palette, {}));
    return true;
}

void Document::applyPalette(const std::optional<Palette>& palette) {
    doc_.palette = palette;
    emit paletteChanged();
}

int Document::remapColours(const ColourMap& map, RemapScope scope, const CellRect& selection, QString* error,
                           int* skipped, int* styleCount) {
    if (skipped)
        *skipped = 0;
    if (styleCount)
        *styleCount = 0;
    std::vector<std::pair<LayerId, CellEdit>> edits;
    std::vector<std::pair<LayerId, TextStyle>> mapped;
    if (scope == RemapScope::Document) {
        edits = bw::remapLayers(stack_, map, skipped);
        mapped = remapStyles(stack_, map);
    } else {
        if (!editable()) {
            if (error)
                *error = editProblem();
            return 0;
        }
        const Layer& l = *active();
        std::optional<CellRect> area;
        if (scope == RemapScope::Selection) {
            if (selection.empty()) {
                if (error)
                    *error = tr("nothing is selected");
                return 0;
            }
            area = CellRect{selection.x - l.props.x, selection.y - l.props.y, selection.width, selection.height};
        }
        CellEdit e = remapEdit(l.cells, map, area, l.props.kind == LayerKind::Pixels);
        if (!e.changes.empty())
            edits.emplace_back(l.props.id, std::move(e));
        // a style belongs to the whole layer: the Layer scope maps it, a
        // selection leaves it
        if (scope == RemapScope::Layer)
            for (auto& m : remapStyles(stack_, map))
                if (m.first == l.props.id)
                    mapped.push_back(std::move(m));
    }
    std::size_t n = 0;
    for (const auto& [id, e] : edits)
        n += e.changes.size();
    if (!n && mapped.empty()) {
        if (error)
            *error = tr("no cell holds a colour the map moves");
        return 0;
    }
    std::vector<LayerPropsEdit> styles;
    for (const auto& [id, style] : mapped)
        styles.push_back(styleEdit(*stack_.find(id), style, doc_.ice));
    emit layersAboutToChange();
    emit commandAboutToPush();
    undo_.push(new PaletteCommand(this, tr("Remap Colours"), doc_.palette, doc_.palette, std::move(edits),
                                  std::move(styles)));
    if (styleCount)
        *styleCount = int(mapped.size());
    return int(n);
}

int Document::snapToMicronColours(const CellRect& selection, QString* error) {
    if (!editable()) {
        if (error)
            *error = editProblem();
        return 0;
    }
    const Layer& l = *active();
    std::optional<CellRect> area;
    if (!selection.empty())
        area = CellRect{selection.x - l.props.x, selection.y - l.props.y, selection.width, selection.height};
    CellEdit e = micronSnapEdit(l.cells, area, l.props.kind == LayerKind::Pixels);
    const int n = int(e.changes.size());
    if (!n) {
        if (error)
            *error = tr("every colour is already one a Micron code writes in three digits");
        return 0;
    }
    std::vector<std::pair<LayerId, CellEdit>> edits;
    edits.emplace_back(l.props.id, std::move(e));
    emit layersAboutToChange();
    emit commandAboutToPush();
    undo_.push(new PaletteCommand(this, tr("Snap to Micron Colours"), doc_.palette, doc_.palette, std::move(edits)));
    return n;
}

int Document::snapToIrc16Colours(const CellRect& selection, QString* error) {
    if (!editable()) {
        if (error)
            *error = editProblem();
        return 0;
    }
    const Layer& l = *active();
    std::optional<CellRect> area;
    if (!selection.empty())
        area = CellRect{selection.x - l.props.x, selection.y - l.props.y, selection.width, selection.height};
    CellEdit e = ircFoldEdit(l.cells, doc_.ice, area, l.props.kind == LayerKind::Pixels);
    const int n = int(e.changes.size());
    if (!n) {
        if (error)
            *error = tr("every colour is already one of the 16");
        return 0;
    }
    std::vector<std::pair<LayerId, CellEdit>> edits;
    edits.emplace_back(l.props.id, std::move(e));
    emit layersAboutToChange();
    emit commandAboutToPush();
    undo_.push(new PaletteCommand(this, tr("Snap to IRC 16 Colours"), doc_.palette, doc_.palette, std::move(edits)));
    return n;
}

bool Document::fitToPalette(std::optional<Palette> palette, int* lost, int* skipped) {
    if (palette == kPalette)
        palette.reset();
    const Palette from = this->palette(), to = palette.value_or(kPalette);
    const ColourMap map = fitColourMap(from, to);
    std::vector<std::pair<LayerId, CellEdit>> edits = bw::remapLayers(stack_, map, skipped);
    const std::vector<std::pair<LayerId, TextStyle>> mapped = remapStyles(stack_, map);
    if (palette == doc_.palette && edits.empty() && mapped.empty()) {
        if (lost)
            *lost = 0;
        return false;
    }
    std::vector<LayerPropsEdit> styles;
    for (const auto& [id, style] : mapped)
        styles.push_back(styleEdit(*stack_.find(id), style, doc_.ice));
    if (lost) {
        // the composite after, against the one before: what the fit left
        // (a generator, live text, a style's ramps) counts too
        LayerStack after = stack_;
        for (const auto& [id, e] : edits)
            e.apply(after.find(id)->cells);
        for (const auto& [id, style] : mapped)
            after.find(id)->props.style = style;
        *lost = lookChanged(doc_.canvas, from, composite(after, compositeOptions()), to);
    }
    emit layersAboutToChange();
    emit commandAboutToPush();
    undo_.push(
        new PaletteCommand(this, tr("Fit to Palette"), doc_.palette, palette, std::move(edits), std::move(styles)));
    return true;
}

bool Document::setIrcBudget(const project::IrcBudget& budget) {
    emit commandAboutToPush();
    if (budget == extras_.ircBudget)
        return false;
    undo_.push(new IrcBudgetCommand(this, extras_.ircBudget, budget));
    return true;
}

void Document::applyIrcBudget(const project::IrcBudget& budget) {
    extras_.ircBudget = budget;
    emit ircBudgetChanged();
}

bool Document::setTarget(Target target) {
    emit commandAboutToPush();
    if (target == extras_.target)
        return false;
    undo_.push(new TargetCommand(this, extras_.target, target));
    return true;
}

void Document::applyTarget(Target target) {
    extras_.target = target;
    emit targetChanged();
}

bool Document::setIrcColours(IrcColours colours) {
    emit commandAboutToPush();
    if (colours == extras_.ircColours)
        return false;
    undo_.push(new IrcColoursCommand(this, extras_.ircColours, colours));
    return true;
}

void Document::applyIrcColours(IrcColours colours) {
    extras_.ircColours = colours;
    emit targetChanged();
}

void Document::setLight(Compass light) {
    if (light == extras_.light)
        return;
    extras_.light = light;
    if (form_ != FileForm::Ansi)
        markUnsaved();
    emit lightChanged(light);
}

bool Document::setFormat(const DocumentFormat& format, const QString& text) {
    emit commandAboutToPush();
    const DocumentFormat before = this->format();
    if (format == before)
        return false;
    std::vector<LayerPropsEdit> restyles;
    if (format.ice != before.ice)
        for (const Layer& l : stack_.layers()) {
            try {
                if (auto e = iceEdit(l, format.ice, fontSources()))
                    restyles.push_back(std::move(*e));
            } catch (const TextError&) {
                // a source that can't be drawn now (its font gone) keeps
                // the cells it has
            }
        }
    if (!restyles.empty())
        emit layersAboutToChange();
    undo_.push(new FormatCommand(this, before, format, text, std::move(restyles)));
    return true;
}

bool Document::setSauceFields(const Sauce& fields) {
    DocumentFormat f = format();
    if (!f.sauce) {
        f.sauce = Sauce::fresh(doc_.canvas.width(), doc_.canvas.height());
        f.sauce->setIce(f.ice);
    }
    Sauce& s = *f.sauce;
    if (s.title == fields.title && s.author == fields.author && s.group == fields.group && s.date == fields.date &&
        s.comments == fields.comments)
        return false;  // the dialog accepted as it was shown: no record added either
    s.title = fields.title;
    s.author = fields.author;
    s.group = fields.group;
    s.date = fields.date;
    s.comments = fields.comments;
    return setFormat(f, tr("SAUCE"));
}

bool Document::setIce(bool on) {
    DocumentFormat f = format();
    f.ice = on;
    if (f.sauce)
        f.sauce->setIce(on);
    return setFormat(f, on ? tr("iCE Colours On") : tr("iCE Colours Off"));
}

bool Document::setLetterSpacing(int px) {
    DocumentFormat f = format();
    // 8 px is also what an unset flag (or no SAUCE) means: leave that alone
    if ((px == 9) == (f.sauce && f.sauce->letterSpacing() == 2))
        return false;
    if (!f.sauce) {
        f.sauce = Sauce::fresh(doc_.canvas.width(), doc_.canvas.height());
        f.sauce->setIce(f.ice);
    }
    f.sauce->setLetterSpacing(px == 9 ? 2 : 1);
    return setFormat(f, tr("%1 px Letter Spacing").arg(px == 9 ? 9 : 8));
}

void Document::applyFormat(const DocumentFormat& format) {
    doc_.sauce = format.sauce;
    const bool ice = doc_.ice != format.ice;
    doc_.ice = format.ice;
    // iCE changes how pixel layers fit over what is under them, and the
    // rungs a style the compositor draws writes.
    const bool pixels = std::any_of(stack_.layers().begin(), stack_.layers().end(), [](const Layer& l) {
        return l.props.kind == LayerKind::Pixels || styledAtComposite(l.props);
    });
    const QRegion cells = ice && pixels ? recomposite(stack_.canvasRect()) : QRegion();
    emit formatChanged();
    if (!cells.isEmpty()) {
        // a layer the switch restyles is its own putProperties
        const QScopedValueRollback<bool> kept(cellsKept_, true);
        emit cellsChanged(cells);
    }
}

bool Document::resizeCanvas(int width, int height, Anchor anchor, const Selection& selection, Cursor cursor,
                            QString* error) {
    const CellShift shift = anchorShift(stack_.width(), stack_.height(), width, height, anchor);
    return resizeCanvasBy(tr("Canvas Size"), width, height, shift, selection,
                          resizedSelection(selection, shift, width, height), cursor, error);
}

bool Document::cropToSelection(const Selection& selection, Cursor cursor, QString* error) {
    const CellRect rect = cropRect(selection, stack_.width(), stack_.height());
    if (rect.empty()) {
        if (error)
            *error = tr("nothing is selected");
        return false;
    }
    return resizeCanvasBy(tr("Crop to Selection"), rect.width, rect.height, cropShift(rect), selection, Selection(),
                          cursor, error);
}

bool Document::trim(const Selection& selection, Cursor cursor, QString* why) {
    const std::optional<CellRect> rect = trimBounds(doc_.canvas);
    if (!rect || (rect->width == stack_.width() && rect->height == stack_.height())) {
        if (why)
            *why = rect ? tr("no edge is blank") : tr("the canvas is blank");
        return false;
    }
    const CellShift shift = cropShift(*rect);
    return resizeCanvasBy(tr("Trim"), rect->width, rect->height, shift, selection,
                          resizedSelection(selection, shift, rect->width, rect->height), cursor, why);
}

bool Document::resizeCanvasBy(const QString& text, int width, int height, CellShift shift,
                              const Selection& selection, const Selection& after, Cursor cursor, QString* error) {
    // `selection` is the view's now, for undo to put back; `after` is the one the step leaves
    if (const auto problem = canvasSizeProblem(stack_, width, height)) {
        if (error)
            *error = QString::fromStdString(*problem);
        return false;
    }
    if (width == stack_.width() && height == stack_.height())
        return true;
    emit layersAboutToChange();
    emit commandAboutToPush();
    // past the end stays where the cursor's cell stays; the view keeps it
    // only while that cell is still at the row's end
    const int toX = std::clamp(cursor.x + shift.dx, 0, width - 1), toY = std::clamp(cursor.y + shift.dy, 0, height - 1);
    const Cursor to{toX, toY, cursor.pastEnd && toX == cursor.x + shift.dx && toY == cursor.y + shift.dy};
    undo_.push(new CanvasSizeCommand(text, this, stack_, width, height, shift, canvasCellWidth(doc_.sauce), selection,
                                     after, cursor, to));
    return true;
}

void Document::replaceContent(project::Project after, LayerId active, const Selection& selection,
                              const Selection& selectionAfter, Cursor cursor, const QString& text,
                              std::uint64_t step) {
    emit layersAboutToChange();
    emit commandAboutToPush();
    const auto side = [](const LayerStack& stack, const LayerStack& other) {
        Content c;
        c.width = stack.width();
        c.height = stack.height();
        for (const Layer& l : stack.layers()) {
            c.order.push_back(l.props.id);
            const Layer* o = other.find(l.props.id);
            // the marks a cell carries count too (identical)
            const bool same = o && o->props == l.props && o->width() == l.width() && o->height() == l.height() && [&] {
                for (int y = 0; y < l.height(); ++y)
                    for (int x = 0; x < l.width(); ++x)
                        if (!identical(l.cells.at(x, y), o->cells.at(x, y)))
                            return false;
                return true;
            }();
            if (!same)
                c.layers.emplace(l.props.id, l);
        }
        return c;
    };
    Content was = side(stack_, after.layers), now = side(after.layers, stack_);
    was.active = active_;
    was.format = format();
    was.palette = doc_.palette;
    was.target = extras_.target;
    was.ircColours = extras_.ircColours;
    was.selection = selection;
    was.cursor = cursor;
    now.active = active;
    now.format = {after.sauce, after.ice};
    now.palette = after.palette;
    now.target = after.target;
    now.ircColours = after.ircColours;
    now.selection = selectionAfter;
    now.cursor = {std::clamp(cursor.x, 0, now.width - 1), std::clamp(cursor.y, 0, now.height - 1),
                  cursor.pastEnd && now.width == was.width && cursor.y < now.height};
    stack_.reserveIds(after.layers.nextId());
    undo_.push(new ContentCommand(text, this, std::move(was), std::move(now), step));
}

std::uint64_t Document::contentStep() const {
    const auto* c = undo_.index() > 0 ? dynamic_cast<const ContentCommand*>(undo_.command(undo_.index() - 1)) : nullptr;
    return c ? c->step() : 0;
}

void Document::applyContent(const Content& content) {
    LayerStack stack(content.width, content.height);
    for (const LayerId id : content.order) {
        const auto changed = content.layers.find(id);
        stack.add(changed != content.layers.end() ? changed->second : *stack_.find(id));
    }
    stack.reserveIds(stack_.nextId());
    const bool resized = content.width != stack_.width() || content.height != stack_.height();
    const bool activated = content.active != active_;
    const bool formatted = !(content.format == format());
    const bool recoloured = content.palette != doc_.palette;
    const bool retargeted = content.target != extras_.target || content.ircColours != extras_.ircColours;
    stack_ = std::move(stack);
    active_ = content.active;
    doc_.sauce = content.format.sauce;
    doc_.ice = content.format.ice;
    doc_.palette = content.palette;
    extras_.target = content.target;
    extras_.ircColours = content.ircColours;
    doc_.canvas = composite(stack_, compositeOptions());
    refreshLayerCanvas();
    if (resized)
        emit canvasResized();
    emit layersChanged();
    if (activated)
        emit activeLayerChanged(active_);
    if (formatted)
        emit formatChanged();
    if (recoloured)
        emit paletteChanged();
    if (retargeted)
        emit targetChanged();
    emit cellsChanged(QRegion(0, 0, stack_.width(), stack_.height()));
    if (resized) {
        emit selectionRequested(content.selection);
        emit cursorRequested(content.cursor);
    }
}

void Document::applyCanvasSize(LayerStack stack, const Selection& selection, Cursor cursor) {
    const LayerId active = active_;
    // ids given since either stack was made aren't given again (PLAN §5)
    const LayerId next = stack_.nextId();
    stack_ = std::move(stack);
    stack_.reserveIds(next);
    active_ = stack_.find(active) ? active : stack_.empty() ? 0 : stack_[0].props.id;
    doc_.canvas = composite(stack_, compositeOptions());
    refreshLayerCanvas();
    emit canvasResized();
    emit layersChanged();
    emit cellsChanged(QRegion(0, 0, stack_.width(), stack_.height()));
    emit selectionRequested(selection);
    emit cursorRequested(cursor);
}

void Document::replace(AnsiDocument doc, const QString& path) {
    undo_.clear();
    doc_ = std::move(doc);
    resetLayers(LayerStack::fromCanvas(doc_.canvas));
    countLostBlink_ = false;
    const Canvas& cv = doc_.canvas;
    for (int y = 0; y < cv.height() && !countLostBlink_; ++y)
        for (int x = 0; x < cv.width() && !countLostBlink_; ++x)
            countLostBlink_ = cv.at(x, y).lostBlink;
    // an .ans keeps no light: the document goes on with the session's
    extras_ = {.light = extras_.light};
    path_ = path;
    form_ = FileForm::Ansi;
    emit reset();
    emit layersChanged();
    emit activeLayerChanged(active_);
    emit pathChanged(path_);
    emit encodingChanged();
    setModified(false);
}

void Document::clear() { clear(Canvas::kDefaultWidth, Canvas::kDefaultHeight, true); }

void Document::clear(int width, int height, bool ice, Target target) {
    undo_.clear();
    doc_ = AnsiDocument{};
    doc_.canvas = Canvas(width, height);
    doc_.ice = ice;
    if (richTarget(target))
        doc_.encoding = TextEncoding::Utf8;
    resetLayers(LayerStack::fromCanvas(doc_.canvas));
    extras_ = {.target = target, .light = extras_.light};
    countLostBlink_ = false;
    path_.clear();
    form_ = FileForm::Ansi;
    emit reset();
    emit layersChanged();
    emit activeLayerChanged(active_);
    emit pathChanged(path_);
    emit encodingChanged();
    setModified(false);
}

bool Document::save(const QString& path, const AnsiOutput& out, QString* error) {
    if (project::isProject(fspath(path))) {
        *error = tr("%1 is a project; save it as a project or choose another name").arg(path);
        return false;
    }
    // QSaveFile writes beside the destination and renames over it on commit,
    // so a failed save never leaves a half-written file.
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        *error = f.errorString();
        return false;
    }
    const auto n = qint64(out.bytes.size());
    errno = 0;
    if (f.write(out.bytes.data(), n) != n || !f.flush()) {
        *error = errno ? QString::fromLocal8Bit(std::strerror(errno)) : f.errorString();
        f.cancelWriting();
        return false;
    }
    if (!f.commit()) {
        *error = f.errorString();
        return false;
    }
    emit fileWritten(path);
    // An XBIN that left out the SAUCE letter spacing, aspect or font name
    // drops them from the document as a step of its own (#319).
    const bool xbin = artFormatFor(QFile::encodeName(path).toStdString()) == ArtFormat::Xbin;
    const bool dropsSauce =
        xbin && doc_.sauce && (out.letterSpacingDropped || out.aspectDropped || !out.fontNameDropped.empty());
    // A step pushed for a file that is now the document's ends a text edit
    // whose layer is still empty first, as any other command does, so the
    // layer is gone before the check of whether the file holds it all.
    if (dropsSauce && (form_ == FileForm::Ansi || flatHoldsAll()))
        emit commandAboutToPush();
    // An .ans holding less than the document doesn't save it: a project
    // stays the document's file, and a flat document stays modified, so
    // nothing discards the layers or snapshots on no disk without asking.
    const bool whole = flatHoldsAll();
    if (!whole && form_ != FileForm::Ansi)
        return true;
    if (path_ != path || form_ != FileForm::Ansi) {
        path_ = path;
        form_ = FileForm::Ansi;
        emit pathChanged(path_);
    }
    countLostBlink_ = false;  // the file written has no blink left to lose
    if (doc_.encoding != out.encoding) {  // and is read back in the encoding it was written in
        doc_.encoding = out.encoding;
        emit encodingChanged();
    }
    if (!xbin) {
        // nor a palette or font, now it is the document's file
        const bool palette = doc_.palette.has_value(), font = doc_.font.has_value();
        doc_.palette.reset();
        doc_.font.reset();
        if (palette)
            emit paletteChanged();
        if (font)
            emit fontChanged();
    } else if (dropsSauce) {
        // nor the SAUCE letter spacing, aspect or font name an XBIN left out.
        // Those are format state the undo stack holds (#319), so dropping
        // them is a step of its own, the clean index after it: undo puts
        // them back as a change, redo drops them again at the saved state.
        DocumentFormat f = format();
        if (out.letterSpacingDropped)
            f.sauce->setLetterSpacing(0);
        if (out.aspectDropped)
            f.sauce->setAspectRatio(0);
        if (!out.fontNameDropped.empty())
            f.sauce->font.clear();
        if (!(f == format()))
            undo_.push(new FormatCommand(this, format(), std::move(f), tr("Save as XBIN")));
    }
    if (whole) {
        undo_.setClean();
        setModified(false);
    } else {
        // Undoing back to how the file was opened no longer matches it.
        undo_.resetClean();
        setModified(true);
    }
    return true;
}

bool Document::flatHoldsAll() const {
    // the font copies count only through text layers that use them, and one
    // cells layer uses none: those left are kept for a redo, not art
    const ProjectExtras none;
    if (stack_.size() != 1 || !(extras_.ircBudget == none.ircBudget && extras_.notes == none.notes &&
                                extras_.snapshots == none.snapshots && extras_.files == none.files &&
                                extras_.target == none.target && extras_.ircColours == none.ircColours))
        return false;
    // a project's own light is in no .ans (#545); a flat document's is the
    // session's, which no file keeps either way
    if (form_ != FileForm::Ansi && extras_.light != none.light)
        return false;
    // an .ans holds a styled layer's look, not its cells and style
    const Layer& l = stack_[0];
    return l.props.kind == LayerKind::Cells && !l.props.style && l.props.visible && l.props.mode == LayerMode::Normal &&
           l.props.x == 0 && l.props.y == 0 && l.width() == stack_.width() && l.height() == stack_.height();
}

bool Document::saveProject(const QString& path, FileForm form, QString* error) {
    try {
        const project::Project p = project();
        if (form == FileForm::ProjectDirectory)
            project::writeDirectory(p, fspath(path));
        else
            project::writeZip(p, fspath(path));
    } catch (const std::exception& e) {
        *error = QString::fromStdString(e.what());
        return false;
    }
    emit fileWritten(path);
    if (path_ != path || form_ != form) {
        path_ = path;
        form_ = form;
        emit pathChanged(path_);
    }
    countLostBlink_ = false;
    if (doc_.font) {  // a project keeps the palette, not the font
        doc_.font.reset();
        emit fontChanged();
    }
    undo_.setClean();
    setModified(false);
    return true;
}

QRegion Document::changedCells(const CellEdit& edit) {
    // one rect per run of cells along a row
    std::vector<QPoint> cells;
    cells.reserve(edit.changes.size());
    for (const CellChange& c : edit.changes)
        if (!identical(c.before, c.after))
            cells.emplace_back(c.x, c.y);
    std::sort(cells.begin(), cells.end(), [](const QPoint& a, const QPoint& b) {
        return a.y() != b.y() ? a.y() < b.y() : a.x() < b.x();
    });
    std::vector<QRect> runs;
    for (size_t i = 0; i < cells.size();) {
        const int y = cells[i].y(), x0 = cells[i].x();
        int x1 = x0;
        for (++i; i < cells.size() && cells[i].y() == y && cells[i].x() <= x1 + 1; ++i)
            x1 = cells[i].x();
        runs.emplace_back(x0, y, x1 - x0 + 1, 1);
    }
    return uniteRects(runs);
}

bool Document::edit(const CellEdit& edit, Cursor before, Cursor after) {
    if (!editable())
        return false;
    std::optional<CellEdit> e = fitLayerEdit(*active(), edit, below(), doc_.ice);
    if (!e)
        return false;
    *e = settleMarks(active()->cells, settleWide(active()->cells, std::move(*e)));
    if (e->changes.empty())
        return false;
    undo_.push(new LayerEditCommand(this, active_, *e, before, after));
    return true;
}

CellEdit Document::previewEdit(const CellEdit& edit, CellEdit* layerCells) {
    if (layerCells)
        *layerCells = {};
    if (!editable())
        return {};
    Layer& layer = *stack_.find(active_);
    std::optional<CellEdit> e = fitLayerEdit(layer, edit, below(), doc_.ice);
    if (!e)
        return {};
    *e = settleMarks(layer.cells, settleWide(layer.cells, std::move(*e)));
    // Applied for the moment, to read the composite, and taken off again.
    e->apply(layer.cells);
    CellEdit out;
    const CompositeOptions opts = compositeOptions();
    // what the layer covers of a reference layer under it, as it will
    const bool cover = layerCells && showsReference();
    if (styledAtComposite(layer.props)) {
        // the style redrawn over the whole layer: each cell it changes
        // and a column either side of it, for a pair beside it (PLAN §16)
        CellRect rect = intersect(dirtyRect(layer, *e), stack_.canvasRect());
        if (!rect.empty())
            rect = intersect({rect.x - 1, rect.y, rect.width + 2, rect.height}, stack_.canvasRect());
        const Canvas fresh = compositeRect(stack_, rect, opts);
        for (int y = rect.y; y < rect.y + rect.height; ++y)
            for (int x = rect.x; x < rect.x + rect.width; ++x)
                if (const Cell& now = fresh.at(x - rect.x, y - rect.y); !identical(now, doc_.canvas.at(x, y)))
                    out.changes.push_back({x, y, doc_.canvas.at(x, y), now});
        if (cover && !rect.empty()) {
            const Canvas styled = styledCells(layer, doc_.ice);
            layerCells->changes.reserve(static_cast<std::size_t>(rect.width) * rect.height);
            for (int y = rect.y; y < rect.y + rect.height; ++y)
                for (int x = rect.x; x < rect.x + rect.width; ++x)
                    layerCells->changes.push_back(
                        {x, y, {}, styled.at(x - layer.props.x, y - layer.props.y)});
        }
    } else {
        for (const auto& [y, x] : compositeCellsOf(*e, layer, doc_.canvas))
            out.changes.push_back({x, y, doc_.canvas.at(x, y), compositeCell(stack_, x, y, opts)});
        if (cover)
            for (const CellChange& c : e->changes) {
                const int x = c.x + layer.props.x, y = c.y + layer.props.y;
                if (doc_.canvas.contains(x, y))
                    layerCells->changes.push_back({x, y, c.before, c.after});
            }
    }
    e->revert(layer.cells);
    return out;
}

// ---- layers -------------------------------------------------------------

bool Document::setActiveLayer(LayerId id) {
    if (!stack_.find(id))
        return false;
    if (id == active_)
        return true;
    emit layersAboutToChange();
    emit activeLayerAboutToChange(id);
    makeActive(id);
    return true;
}

Cell Document::blankCell() const {
    const Layer* l = active();
    if (l && l->props.kind != LayerKind::Pixels && stack_.indexOf(active_) == std::size_t(0))
        return Cell{};
    return transparentCell();
}

PastePixels Document::pastePixels() const {
    const Layer* l = active();
    return {l && l->props.kind == LayerKind::Pixels, doc_.ice};
}

std::vector<Glyph> Document::unheldGlyphs(const CellEdit& edit) const {
    const Layer* l = active();
    if (!l || l->props.kind != LayerKind::Pixels)
        return {};
    // as fitLayerEdit refuses a change: on the layer, its last change to a cell
    CellEdit e = toLayerEdit(*l, edit);
    std::stable_sort(e.changes.begin(), e.changes.end(),
                     [](const CellChange& a, const CellChange& b) { return a.y != b.y ? a.y < b.y : a.x < b.x; });
    std::vector<Glyph> out;
    bool half = false;  // a wide character's second half, its lead off the edit
    for (const CellChange& c : e.changes) {
        if (c.after.transparent || halfBlocks(c.after, true))
            continue;
        if (c.after.ch.isContinuation())
            half = true;
        else if (std::find(out.begin(), out.end(), c.after.ch) == out.end())
            out.push_back(c.after.ch);
    }
    if (out.empty() && half)
        out.push_back(Glyph::continuation());
    return out;
}

Cell Document::shownBelow(int x, int y) const {
    return compositeCellBelow(stack_, stack_.indexOf(active_).value_or(0), x, y, compositeOptions());
}

std::function<Cell(int, int)> Document::below() const {
    return [this](int x, int y) { return shownBelow(x, y); };
}

QString Document::editProblem() const {
    const Layer* l = active();
    if (!l)
        return tr("there is no active layer");
    if (l->props.locked)
        return tr("the layer is locked");
    if (!l->props.visible)
        return tr("the layer is hidden");
    switch (l->props.kind) {
    case LayerKind::Cells:
    case LayerKind::Pixels: return {};
    case LayerKind::Text: return l->props.text ? tr("a live Text layer is drawn from its text") : QString();
    case LayerKind::Generator: return tr("a Generator layer is drawn by its generator");
    case LayerKind::Reference: return tr("a Reference layer holds a picture, not cells");
    }
    return {};
}

bool Document::editable() const {
    const Layer* l = active();
    if (!l || !l->props.visible || l->props.locked)
        return false;
    switch (l->props.kind) {
    case LayerKind::Cells:
    case LayerKind::Pixels: return true;
    // a live text layer's cells are drawn from its source
    case LayerKind::Text: return !l->props.text;
    case LayerKind::Generator:
    case LayerKind::Reference: return false;
    }
    return false;
}

std::string Document::freeLayerName(const QString& pattern) const {
    int n = 1;
    const auto taken = [this](const std::string& name) {
        return std::any_of(stack_.layers().begin(), stack_.layers().end(),
                           [&](const Layer& l) { return l.props.name == name; });
    };
    while (taken(pattern.arg(n).toStdString()))
        ++n;
    return pattern.arg(n).toStdString();
}

LayerId Document::addLayer(LayerKind kind) {
    emit commandAboutToPush();
    std::string name = freeLayerName(tr("Layer %1"));
    emit layersAboutToChange();
    const std::optional<std::size_t> at = stack_.indexOf(active_);
    Layer layer = makeLayer(kind, stack_.width(), stack_.height(), std::move(name));
    auto* c = LayerStackCommand::add(this, std::move(layer), at ? *at + 1 : stack_.size(),
                                     kind == LayerKind::Pixels ? tr("New Pixels Layer") : tr("New Cells Layer"));
    undo_.push(c);
    return c->layerId();
}

LayerId Document::addTextLayer(const TextSource& source, int x, int y, const FontStore* held,
                               const std::optional<TextStyle>& style) {
    emit commandAboutToPush();
    FontSources from = fontSources();
    from.held = held;
    if (style ? styledTextProblem(source, *style, from) : textSourceProblem(source, from))
        return 0;
    if (!fontCountAllowed(source.face, nullptr))
        return 0;
    keepFont(source.face, held);
    Layer layer = makeTextLayer(source, freeLayerName(tr("Text %1")), x, y, fontSources());
    if (style) {
        LayerProperties props = layer.props;
        props.style = style;
        applyLayerProperties(layer, std::move(props), fontSources(), doc_.ice);
    }
    emit layersAboutToChange();
    const std::optional<std::size_t> at = stack_.indexOf(active_);
    auto* c = LayerStackCommand::add(this, std::move(layer), at ? *at + 1 : stack_.size(), tr("New Text Layer"));
    undo_.push(c);
    return c->layerId();
}

LayerId Document::addReferenceLayer(ReferenceImage picture) {
    emit commandAboutToPush();
    Layer layer = makeLayer(LayerKind::Reference, 0, 0, freeLayerName(tr("Reference %1")));
    layer.props.reference = std::move(picture);
    if (project::layerReferenceProblem(layer.props))
        return 0;
    emit layersAboutToChange();
    auto* c = LayerStackCommand::add(this, std::move(layer), stack_.size(), tr("New Reference Layer"));
    undo_.push(c);
    return c->layerId();
}

LayerId Document::addGeneratorLayer(Layer layer, std::map<std::string, std::string> files) {
    emit commandAboutToPush();
    const LayerId id = layer.props.id;
    if (layer.props.kind != LayerKind::Generator || id == 0 || id != stack_.nextId())
        return 0;
    const std::string dir = generator::directory(id);
    for (const auto& [path, bytes] : files)
        if (!path.starts_with(dir))
            return 0;
    const auto held = extras_.files.lower_bound(dir);
    if (!files.contains(dir + std::string(generator::kSpecFile)) ||
        (held != extras_.files.end() && held->first.starts_with(dir)))
        return 0;
    emit layersAboutToChange();
    const std::optional<std::size_t> at = stack_.indexOf(active_);
    auto* c = LayerStackCommand::add(this, std::move(layer), at ? *at + 1 : stack_.size(), tr("Add Generator Layer"));
    c->keepFiles(std::move(files));
    undo_.push(c);
    return c->layerId();
}

bool Document::dropNewTextLayer(LayerId id) {
    const Layer* l = stack_.find(id);
    if (!l || !l->props.text || !l->props.text->text.empty())
        return false;
    // the step that added the layer, with nothing after it, done or undone,
    // but changes to the layer's own properties (its typing)
    int added = -1;
    for (int i = undo_.count() - 1; i >= 0 && added < 0; --i) {
        const QUndoCommand* c = undo_.command(i);
        if (const auto* s = dynamic_cast<const LayerStackCommand*>(c); s && s->adds(id))
            added = i;
        else if (const auto* p = dynamic_cast<const LayerPropsCommand*>(c); !p || p->layerId() != id)
            return false;
    }
    if (added < 0 || undo_.index() <= added)
        return false;
    emit layersAboutToChange();
    undo_.setIndex(added);
    undo_.push(new DropRedoCommand);
    undo_.undo();
    return true;
}

bool Document::setTextSource(LayerId id, TextSource source, const QString& text, std::uint64_t typingRun,
                             const FontStore* held) {
    emit commandAboutToPush();
    FontSources from = fontSources();
    from.held = held;
    const Layer* l = stack_.find(id);
    if (!l || l->props.kind != LayerKind::Text || !l->props.text || *l->props.text == source ||
        textSourceProblem(source, from))
        return false;
    if (source.face != l->props.text->face && !fontCountAllowed(source.face, l))
        return false;
    keepFont(source.face, held);
    emit layersAboutToChange();
    undo_.push(new LayerPropsCommand(this, textEdit(*l, std::move(source), typingRun, doc_.ice), text));
    return true;
}

bool Document::canBake(const Layer* l) {
    if (!l)
        return false;
    if (l->props.kind == LayerKind::Text)
        return bool(l->props.text);
    if (l->props.kind == LayerKind::Generator)
        return true;
    return (l->props.kind == LayerKind::Cells || l->props.kind == LayerKind::Pixels) && l->props.style;
}

bool Document::bakeLayer(LayerId id) {
    if (!canBake(stack_.find(id)))
        return false;
    emit commandAboutToPush();
    // ending an edit can drop an empty layer: look again
    const Layer* l = stack_.find(id);
    if (!canBake(l))
        return false;
    const QString name = l->props.kind == LayerKind::Text        ? tr("Bake Text")
                         : l->props.kind == LayerKind::Generator ? tr("Bake Generator")
                                                                 : tr("Bake Layer Style");
    emit layersAboutToChange();
    undo_.push(new LayerPropsCommand(this, bakeEdit(*l, doc_.ice), name));
    return true;
}

std::string Document::copyLayerName(const std::string& name) const {
    const QString base = QString::fromStdString(name);
    const auto taken = [this](const std::string& n) {
        return std::any_of(stack_.layers().begin(), stack_.layers().end(),
                           [&](const Layer& l) { return l.props.name == n; });
    };
    std::string copy = tr("%1 copy").arg(base).toStdString();
    for (int n = 2; taken(copy); ++n)
        copy = tr("%1 copy %2").arg(base, QString::number(n)).toStdString();
    return copy;
}

bool Document::canDuplicate(LayerId id) const {
    const Layer* l = stack_.find(id);
    if (!l || stack_.size() >= project::kMaxLayers)
        return false;
    std::size_t cells = 0;
    for (const Layer& each : stack_.layers())
        cells += std::size_t(each.width()) * std::size_t(each.height());
    if (cells + std::size_t(l->width()) * std::size_t(l->height()) > project::kMaxTotalCells)
        return false;
    if (l->props.kind != LayerKind::Generator)
        return true;
    // the copy's files go under the id it will have, which no kept file uses
    const LayerId next = stack_.nextId();
    if (next == 0)
        return false;
    const std::string dir = generator::directory(next);
    const auto held = extras_.files.lower_bound(dir);
    return held == extras_.files.end() || !held->first.starts_with(dir);
}

LayerId Document::duplicateLayer(LayerId id) {
    if (!canDuplicate(id))
        return 0;
    const std::uint64_t moves = undoMoves_;
    emit commandAboutToPush();
    // a floating selection lands on the layer before the copy is taken
    emit layersAboutToChange();
    // ending an edit can drop an empty layer: look again
    if (undoMoves_ != moves && !canDuplicate(id))
        return 0;
    const std::size_t at = *stack_.indexOf(id);
    Layer copy = stack_[at];
    copy.props.id = 0;
    copy.props.name = copyLayerName(copy.props.name);
    std::map<std::string, std::string> files;
    if (copy.props.kind == LayerKind::Generator) {
        copy.props.id = stack_.nextId();
        const std::string from = generator::directory(id), to = generator::directory(copy.props.id);
        for (auto f = extras_.files.lower_bound(from); f != extras_.files.end() && f->first.starts_with(from); ++f)
            files[to + f->first.substr(from.size())] = f->second;
    }
    auto* c = LayerStackCommand::add(this, std::move(copy), at + 1, tr("Duplicate Layer"));
    c->keepFiles(std::move(files));
    undo_.push(c);
    return c->layerId();
}

std::optional<QString> Document::mergeDownProblem(LayerId id, bool cells) const {
    return checkMergeDown(id, cells, nullptr);
}

std::optional<QString> Document::checkMergeDown(LayerId id, bool cells, Layer* out) const {
    const std::optional<std::size_t> at = stack_.indexOf(id);
    if (!at)
        return tr("No layer to merge");
    if (*at == 0)
        return tr("Nothing to merge into: the layer is at the bottom");
    const Layer& upper = stack_[*at];
    const Layer& lower = stack_[*at - 1];
    const std::optional<MergeProblem> p = mergeProblem(lower, upper, cells, doc_.ice);
    if (!p && cells) {
        // the project must still hold every layer's cells
        std::size_t total = 0;
        for (const Layer& l : stack_.layers())
            if (l.props.id != upper.props.id && l.props.id != lower.props.id)
                total += std::size_t(l.width()) * std::size_t(l.height());
        const CellRect both = mergedBounds(lower, upper, doc_.ice);
        if (total + std::size_t(both.width) * std::size_t(both.height) > project::kMaxTotalCells)
            return tr("The merged layer would make the project too large");
        // what the rules above can't see from the two layers alone: text
        // cells pixels above can't cover, a wide pair coloured by both
        Layer merged = mergeLayers(lower, upper, doc_.ice);
        if (!mergeKeepsPicture(stack_, *at, merged, compositeOptions()))
            return tr("The result would look different");
        if (out)
            *out = std::move(merged);
    }
    if (!p)
        return std::nullopt;
    switch (*p) {
    case MergeProblem::Hidden: return tr("Can't merge a hidden layer, or into one");
    case MergeProblem::Locked: return tr("Can't merge a locked layer, or into one");
    case MergeProblem::LowerKind:
        return tr("Can only merge into a cells layer without a style: bake the layer below first");
    case MergeProblem::UpperKind: return tr("A reference layer has no cells to merge");
    case MergeProblem::Mode: return tr("The layer below is chars-only or colours-only and this layer's mode isn't");
    case MergeProblem::Uncovered:
        return tr("The layer has cells over transparent cells of the layer below, where its mode or pixels "
                  "show the layers under both");
    case MergeProblem::TooLarge: return tr("The merged layer would be too large");
    }
    return std::nullopt;
}

bool Document::mergeDown(LayerId id, QString* why) {
    // The merged layer and the picture check, once: again only when ending
    // an edit changed the stack (it can drop an empty layer).
    Layer merged;
    const auto refused = [&] {
        const std::optional<QString> problem = checkMergeDown(id, true, &merged);
        if (problem && why)
            *why = *problem;
        return problem.has_value();
    };
    if (refused())
        return false;
    const std::uint64_t moves = undoMoves_;
    emit commandAboutToPush();
    // a floating selection lands on its layer here, as its own step
    emit layersAboutToChange();
    if (undoMoves_ != moves && refused())
        return false;
    const std::size_t at = *stack_.indexOf(id);
    const Layer& lower = stack_[at - 1];
    LayerPropsEdit edit = propsEdit(lower, merged.props, 0, doc_.ice);
    edit.cellsBefore = lower.cells;
    edit.cellsAfter = std::move(merged.cells);
    undo_.push(new MergeDownCommand(this, id, std::move(edit), tr("Merge Down")));
    return true;
}

bool Document::removeLayer(LayerId id) {
    if (!stack_.indexOf(id) || stack_.size() < 2)
        return false;
    emit commandAboutToPush();
    // ending an edit can drop an empty layer: look again
    const std::optional<std::size_t> at = stack_.indexOf(id);
    if (!at || stack_.size() < 2)
        return false;
    emit layersAboutToChange();
    LayerId after = active_;
    if (id == active_)
        after = stack_[*at > 0 ? *at - 1 : 1].props.id;
    undo_.push(LayerStackCommand::remove(this, id, after, tr("Delete Layer")));
    return true;
}

bool Document::moveLayer(LayerId id, std::size_t index) {
    // The layer's place and where it would go: nothing to announce when they are one.
    const auto place = [&]() -> std::optional<std::pair<std::size_t, std::size_t>> {
        const std::optional<std::size_t> at = stack_.indexOf(id);
        if (!at || stack_.empty())
            return std::nullopt;
        const std::size_t to = std::min(index, stack_.size() - 1);
        if (to == *at)
            return std::nullopt;
        return std::pair{*at, to};
    };
    if (!place())
        return false;
    emit commandAboutToPush();
    // ending an edit can drop an empty layer: look again
    const auto moved = place();
    if (!moved)
        return false;
    const auto [at, to] = *moved;
    emit layersAboutToChange();
    undo_.push(LayerStackCommand::move(this, id, to, to > at ? tr("Raise Layer") : tr("Lower Layer")));
    return true;
}

void Document::previewLayerOffset(LayerId id, CellRect from, QPoint to) {
    Layer* layer = stack_.find(id);
    QRegion cells;
    CellRect moved = from;
    if (layer) {
        const QScopedValueRollback<int> x(layer->props.x, to.x()), y(layer->props.y, to.y());
        moved = unite(from, layer->bounds(), stack_.canvasRect());
        cells = recomposite(moved);
    } else
        cells = recomposite(from);
    if (!cells.isEmpty())
        emit cellsChanged(cells);
    if (!showsReference())
        return;
    // what it covers moved: the cells it shows otherwise at the two offsets
    moved = intersect(moved, stack_.canvasRect());
    if (!layer || styledAtComposite(layer->props))
        touchLayerCells(QRect(moved.x, moved.y, moved.width, moved.height));
    else
        touchLayerCells(otherCells(layer->cells, {from.x, from.y}, layer->cells, to, moved));
}

bool Document::setLayerProperties(LayerId id, LayerProperties props, const QString& text) {
    emit commandAboutToPush();
    const Layer* l = stack_.find(id);
    if (!l)
        return false;
    const LayerProperties before = l->props;
    props.id = id;
    if (props == before)
        return false;
    // a text source only on a text layer, and one that can be drawn
    if (props.text && (props.kind != LayerKind::Text || textSourceProblem(*props.text, fontSources())))
        return false;
    // a style the layer can hold and can draw, the box it grows included
    if (layerStyleProblem(props, fontSources()))
        return false;
    if (props.text && !(before.text && props.text->face == before.text->face) &&
        !fontCountAllowed(props.text->face, l))
        return false;
    if (props.text)
        keepFont(props.text->face);
    // A name or the alpha lock changes no cell: a tool keeps what it holds
    // (a drag redoes itself with the new lock).
    LayerProperties same = props;
    same.name = before.name;
    same.alphaLocked = before.alphaLocked;
    if (same != before)
        emit layersAboutToChange();
    undo_.push(new LayerPropsCommand(this, propsEdit(*l, std::move(props), 0, doc_.ice), text));
    return true;
}

std::optional<std::string> Document::keptFile(const std::string& path) const {
    const auto it = extras_.files.find(path);
    return it == extras_.files.end() ? std::nullopt : std::optional(it->second);
}

std::optional<generator::Spec> Document::generatorSpec(LayerId id, QString* error) const {
    project::Project p;
    p.layers = stack_;
    p.files = extras_.files;
    try {
        return generator::layerSpec(p, id);
    } catch (const generator::GeneratorError& e) {
        if (error)
            *error = QString::fromStdString(e.what());
        return std::nullopt;
    }
}

namespace {

std::string paramsPath(LayerId id) { return generator::directory(id) + std::string(generator::kParamsFile); }
std::string specPath(LayerId id) { return generator::directory(id) + std::string(generator::kSpecFile); }

} // namespace

bool Document::setGeneratorParam(LayerId id, const std::string& name, const generator::ParamValue& value,
                                 QString* error) {
    const std::optional<generator::Spec> spec = generatorSpec(id, error);
    if (!spec)
        return false;
    if (const Layer* locked = stack_.find(id); locked && locked->props.locked) {
        if (error)
            *error = tr("The layer is locked");
        return false;
    }
    const std::optional<std::string> before = keptFile(paramsPath(id));
    std::string after;
    try {
        after = generator::withParam(*spec, before.value_or(std::string()), name, value);
    } catch (const generator::GeneratorError& e) {
        if (error)
            *error = QString::fromStdString(e.what());
        return false;
    }
    if (before == after)
        return false;
    const Layer& l = *stack_.find(id);
    const std::uint64_t serial = ++generatorSerial_;
    undo_.push(new LayerPropsCommand(this, propsEdit(l, l.props), tr("Generator Parameter"),
                                     LayerPropsCommand::GeneratorStep{serial, before, after, l.cells, l.cells}));
    emit generatorRunWanted(id, serial);
    return true;
}

bool Document::requestGeneratorRun(LayerId id, QString* error) {
    const Layer* l = stack_.find(id);
    if (!l || l->props.kind != LayerKind::Generator)
        return false;
    if (l->props.locked) {
        if (error)
            *error = tr("The layer is locked");
        return false;
    }
    runAsked_[id] = undoMoves_;
    emit generatorRunWanted(id, 0);
    return true;
}

bool Document::applyGeneratorRun(std::uint64_t serial, LayerId id, const std::optional<std::string>& params,
                                 const std::optional<std::string>& spec, Canvas cells) {
    const Layer* l = stack_.find(id);
    if (!l || l->props.kind != LayerKind::Generator || keptFile(paramsPath(id)) != params ||
        keptFile(specPath(id)) != spec)
        return false;
    if (serial == 0) {
        // A Run asked for before a lock lands nothing on the locked layer.
        if (l->props.locked)
            return false;
        // An edit undone since the Run was asked for (a parameter step put
        // back to the params the run read, or any other) stays to be
        // redone: the result, which would push over it, is dropped.
        const auto asked = runAsked_.find(id);
        if (undo_.canRedo() && (asked == runAsked_.end() || asked->second != undoMoves_))
            return false;
        if (cells != l->cells)
            undo_.push(new LayerPropsCommand(this, propsEdit(*l, l->props), tr("Run Generator"),
                                             LayerPropsCommand::GeneratorStep{0, params, params, l->cells, cells}));
        return true;
    }
    // The newest step on this layer's generator in the whole stack, done or
    // undone, and it must be done: a step that came after it, though undone
    // since, holds the cells this one has now as its cells before, so this
    // one's can't change under it.
    // A Canvas Size step after it, done or undone, holds the whole stack
    // from before or after it, cells included, so this step's cells can't
    // change under it either (PLAN §5, Canvas Size).
    for (int i = undo_.count() - 1; i >= 0; --i) {
        if (dynamic_cast<const CanvasSizeCommand*>(undo_.command(i)))
            return false;
        // a Merge Down holds the layer's cells as they were merged
        if (const auto* m = dynamic_cast<const MergeDownCommand*>(undo_.command(i)); m && m->merges(id))
            return false;
        const auto* c = dynamic_cast<const LayerPropsCommand*>(undo_.command(i));
        if (!c || !c->generator() || c->layerId() != id)
            continue;
        if (c->generator()->serial != serial || i >= undo_.index())
            return false;
        if (cells == c->generator()->cellsAfter)
            return true;
        const_cast<LayerPropsCommand*>(c)->setCellsAfter(cells);
        // a save holding this step holds the cells it had before; check
        // before re-measuring, which can drop steps and shift the indexes
        if (undo_.cleanIndex() > i)
            undo_.resetClean();
        undo_.stepChanged(c);
        putGenerator(id, params, cells);
        return true;
    }
    return false;
}

void Document::putGenerator(LayerId id, const std::optional<std::string>& params, const Canvas& cells) {
    Layer* layer = stack_.find(id);
    if (!layer)
        return;
    if (params)
        extras_.files[paramsPath(id)] = *params;
    else
        extras_.files.erase(paramsPath(id));
    QRegion changed, touched;
    if (layer->cells != cells) {
        const CellRect before = layer->bounds();
        Canvas was = std::exchange(layer->cells, cells);
        const CellRect run = intersect(unite(before, layer->bounds(), stack_.canvasRect()), stack_.canvasRect());
        changed = recomposite(run);
        if (showsReference()) {
            const QPoint at(layer->props.x, layer->props.y);
            touched = styledAtComposite(layer->props) ? QRegion(QRect(run.x, run.y, run.width, run.height))
                                                      : otherCells(was, at, layer->cells, at, run);
        }
        if (id == active_)
            refreshLayerCanvas();
    }
    emit generatorChanged(id);
    if (!changed.isEmpty())
        emit cellsChanged(changed);
    touchLayerCells(touched);
}

bool Document::renameLayer(LayerId id, const QString& name) {
    const Layer* l = stack_.find(id);
    std::string trimmed = trimmedLayerName(name.toStdString());
    if (!l || trimmed.empty())
        return false;
    LayerProperties p = l->props;
    p.name = std::move(trimmed);
    return setLayerProperties(id, p, tr("Rename Layer"));
}

bool Document::setLayerVisible(LayerId id, bool visible) {
    const Layer* l = stack_.find(id);
    if (!l)
        return false;
    LayerProperties p = l->props;
    p.visible = visible;
    return setLayerProperties(id, p, visible ? tr("Show Layer") : tr("Hide Layer"));
}

bool Document::setLayerAlphaLocked(LayerId id, bool on) {
    const Layer* l = stack_.find(id);
    if (!l)
        return false;
    LayerProperties p = l->props;
    p.alphaLocked = on;
    return setLayerProperties(id, p, on ? tr("Alpha Lock On") : tr("Alpha Lock Off"));
}

bool Document::setLayerLocked(LayerId id, bool on) {
    const Layer* l = stack_.find(id);
    if (!l)
        return false;
    LayerProperties p = l->props;
    p.locked = on;
    return setLayerProperties(id, p, on ? tr("Lock Layer") : tr("Unlock Layer"));
}

bool Document::setLayerMode(LayerId id, LayerMode mode) {
    const Layer* l = stack_.find(id);
    if (!l || l->props.kind == LayerKind::Pixels)
        return false;
    LayerProperties p = l->props;
    p.mode = mode;
    return setLayerProperties(id, p, tr("Layer Mode"));
}

void Document::resetLayers(LayerStack stack) {
    stack_ = std::move(stack);
    active_ = stack_.empty() ? 0 : stack_[0].props.id;
    doc_.canvas = composite(stack_, compositeOptions());
    refreshLayerCanvas();
}

void Document::refreshLayerCanvas() {
    const Layer* l = active();
    layerCanvas_ = l ? bw::layerCanvas(*l, stack_.width(), stack_.height()) : Canvas(stack_.width(), stack_.height());
}

QRegion Document::otherCells(const Canvas& a, QPoint aAt, const Canvas& b, QPoint bAt, CellRect rect) {
    const Cell none = transparentCell();
    const auto at = [&](const Canvas& c, QPoint o, int x, int y) -> const Cell& {
        const long long lx = 1LL * x - o.x(), ly = 1LL * y - o.y();
        return lx >= 0 && ly >= 0 && lx < c.width() && ly < c.height() ? c.at(int(lx), int(ly)) : none;
    };
    CellEdit diff;
    for (int y = rect.y; y < rect.y + rect.height; ++y)
        for (int x = rect.x; x < rect.x + rect.width; ++x)
            if (const Cell &was = at(a, aAt, x, y), &now = at(b, bAt, x, y); !identical(was, now))
                diff.changes.push_back({x, y, was, now});
    return changedCells(diff);
}

QRegion Document::recomposite(CellRect rect) {
    // a column either side, for a pair beside the rect (PLAN §16)
    rect = intersect(rect, stack_.canvasRect());
    if (!rect.empty())
        rect = intersect({rect.x - 1, rect.y, rect.width + 2, rect.height}, stack_.canvasRect());
    const Canvas fresh = compositeRect(stack_, rect, compositeOptions());
    CellEdit diff;
    for (int y = rect.y; y < rect.y + rect.height; ++y)
        for (int x = rect.x; x < rect.x + rect.width; ++x) {
            Cell& cell = doc_.canvas.at(x, y);
            const Cell& now = fresh.at(x - rect.x, y - rect.y);
            if (!identical(now, cell)) {
                diff.changes.push_back({x, y, cell, now});
                cell = now;
            }
        }
    return changedCells(diff);
}

void Document::applyLayerEdit(LayerId id, const CellEdit& layerEdit, bool revert) {
    Layer* layer = stack_.find(id);
    if (!layer)
        return;
    if (revert)
        layerEdit.revert(layer->cells);
    else
        layerEdit.apply(layer->cells);
    if (styledAtComposite(layer->props)) {
        // any cell can restyle the whole layer
        if (id == active_)
            for (const CellChange& c : layerEdit.changes)
                if (doc_.canvas.contains(c.x + layer->props.x, c.y + layer->props.y))
                    layerCanvas_.at(c.x + layer->props.x, c.y + layer->props.y) = layer->cells.at(c.x, c.y);
        const CellRect dirty = intersect(dirtyRect(*layer, layerEdit), stack_.canvasRect());
        const QRegion cells = recomposite(dirty);
        if (!cells.isEmpty())
            emit cellsChanged(cells);
        else if (id == active_ && !layerEdit.changes.empty())
            emit activeCellsReplaced();
        if (!dirty.empty())
            touchLayerCells(QRect(dirty.x, dirty.y, dirty.width, dirty.height));
        return;
    }
    const CompositeOptions opts = compositeOptions();
    // the layer's cells changed, whether or not the composite did
    const bool cover = showsReference();
    CellEdit diff, touched;
    for (const CellChange& c : layerEdit.changes) {
        const int x = c.x + layer->props.x, y = c.y + layer->props.y;
        if (!doc_.canvas.contains(x, y))
            continue;
        if (id == active_)
            layerCanvas_.at(x, y) = layer->cells.at(c.x, c.y);
        if (cover)
            touched.changes.push_back({x, y, c.before, c.after});
    }
    for (const auto& [y, x] : compositeCellsOf(layerEdit, *layer, doc_.canvas)) {
        Cell& cell = doc_.canvas.at(x, y);
        const Cell now = compositeCell(stack_, x, y, opts);
        if (!identical(now, cell)) {
            diff.changes.push_back({x, y, cell, now});
            cell = now;
        }
    }
    const QRegion cells = changedCells(diff);
    if (!cells.isEmpty())
        emit cellsChanged(cells);
    else if (id == active_ && !layerEdit.changes.empty())
        emit activeCellsReplaced();
    if (cover)
        touchLayerCells(changedCells(touched));
}

bool Document::showsReference() const {
    return std::any_of(stack_.layers().begin(), stack_.layers().end(), [](const Layer& l) {
        return l.props.kind == LayerKind::Reference && l.props.visible && l.props.reference;
    });
}

void Document::touchLayerCells(const QRegion& cells) {
    if (!cells.isEmpty() && showsReference())
        emit layerCellsChanged(cells);
}

LayerId Document::insertLayer(Layer layer, std::size_t index) {
    const CellRect bounds = layer.bounds();
    const LayerId id = stack_.add(std::move(layer), index);
    const QRegion cells = recomposite(bounds);
    emit layersChanged();
    if (!cells.isEmpty()) {
        // the active layer is as it was, until the command makes another
        // active (activeLayerChanged)
        const QScopedValueRollback<bool> kept(cellsKept_, true);
        emit cellsChanged(cells);
    }
    return id;
}

Layer Document::takeLayer(LayerId id) {
    Layer layer = *stack_.remove(id);
    const QRegion cells = recomposite(layer.bounds());
    emit layersChanged();
    if (!cells.isEmpty()) {
        const QScopedValueRollback<bool> kept(cellsKept_, id != active_);
        emit cellsChanged(cells);
    }
    return layer;
}

void Document::placeLayer(LayerId id, std::size_t index) {
    stack_.move(id, index);
    const QRegion cells = recomposite(stack_.find(id)->bounds());
    emit layersChanged();
    if (!cells.isEmpty()) {
        // no layer's cells or place change, only what covers what
        const QScopedValueRollback<bool> kept(cellsKept_, true);
        emit cellsChanged(cells);
    }
}

void Document::putMergeDown(Layer& upper, std::size_t index, const LayerPropsEdit& lower, LayerId active,
                            bool revert) {
    const LayerId upperId = upper.props.id;
    if (!revert)
        upper = *stack_.remove(upperId);
    Layer* low = stack_.find(lower.id);
    if (!low)
        return;
    const CellRect canvas = stack_.canvasRect();
    const CellRect before = unite(low->bounds(), upper.bounds(), canvas);
    applyEdit(*low, lower, revert, fontSources());
    const CellRect area = unite(before, low->bounds(), canvas);
    if (revert) {
        stack_.add(std::move(upper), index);
        upper = Layer();
        upper.props.id = upperId;
    }
    // the two layers' cells as one change: no composite in between
    const QRegion cells = recomposite(area);
    const bool replaced = active_ == lower.id || active_ == upperId;
    if (active_ == lower.id)
        refreshLayerCanvas();
    emit layersChanged();
    if (!cells.isEmpty()) {
        const QScopedValueRollback<bool> kept(cellsKept_, !replaced);
        emit cellsChanged(cells);
    } else if (active_ == lower.id && active == active_)
        emit activeCellsReplaced();
    makeActive(active);
}

void Document::scanFontsFolder(const QString& folder) {
    if (!fontScanner_) {
        fontScanner_ = new FontScanner(this);
        connect(fontScanner_, &FontScanner::changed, this, [this] {
            fontsFolder_ = fontScanner_->catalogue();
            emit fontsFolderChanged();
        });
    }
    fontScanner_->start(folder);
}

bool Document::fontsScanning() const { return fontScanner_ && fontScanner_->scanning(); }

void Document::setFontsFolder(std::shared_ptr<const FontCatalogue> catalogue) {
    if (fontScanner_)
        fontScanner_->cancel();
    fontsFolder_ = std::move(catalogue);
    emit fontsFolderChanged();
}

bool Document::fontCountAllowed(const FaceRef& face, const Layer* replaced) {
    if (const auto problem = project::fontCountProblem(stack_, face, replaced)) {
        emit fontLimitRefused(QString::fromStdString(*problem));
        return false;
    }
    return true;
}

void Document::keepFont(const FaceRef& face, const FontStore* held) {
    // a TheDraw font from the folder (or held) becomes the project's copy
    FontSources from = fontSources();
    from.held = held;
    if (face.kind == FaceRef::Kind::Tdf)
        if (FontFilePtr file = from.file(face.file))
            extras_.fonts.add(std::move(file));
}

FontSources Document::fontSources() const {
    return {&extras_.fonts, fontsFolder_ ? &fontsFolder_->store : nullptr};
}

void Document::putProperties(const LayerPropsEdit& edit, bool revert) {
    const LayerId id = edit.id;
    Layer* layer = stack_.find(id);
    if (!layer)
        return;
    const LayerProperties was = layer->props;
    const CellRect before = layer->bounds();
    // the layer's cells, to tell a tool whether the active layer's changed
    // under it (cellsKept; activeCellsReplaced where the composite didn't)
    const Canvas cellsWere = layer->cells;
    // a step changing a live text layer's source replaces its cells
    const bool redrawn = applyEdit(*layer, edit, revert, fontSources());
    const LayerProperties& now = layer->props;
    // Only these change the composite (locks and the name are the tools').
    const bool shows = was.visible != now.visible || was.kind != now.kind || was.mode != now.mode ||
                       was.style != now.style || redrawn || before != layer->bounds();
    const QRegion cells = shows ? recomposite(unite(before, layer->bounds(), stack_.canvasRect())) : QRegion();
    if (id == active_ && (before != layer->bounds() || redrawn))
        refreshLayerCanvas();
    const bool held = before == layer->bounds() && (!redrawn || cellsWere == layer->cells);
    emit layersChanged();
    if (!cells.isEmpty()) {
        const QScopedValueRollback<bool> kept(cellsKept_, id != active_ || held);
        emit cellsChanged(cells);
    } else if (id == active_ && !held)
        emit activeCellsReplaced();
}

void Document::makeActive(LayerId id) {
    if (!stack_.find(id) || id == active_)
        return;
    active_ = id;
    refreshLayerCanvas();
    emit activeLayerChanged(id);
}

void Document::setModified(bool on) {
    if (modified_ == on)
        return;
    modified_ = on;
    emit modifiedChanged(on);
}

} // namespace bw
