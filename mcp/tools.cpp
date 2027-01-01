#include "tools.h"

#include "blockwright/ansi.h"
#include "blockwright/composite.h"
#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/palette.h"
#include "blockwright/render.h"
#include "blockwright/steps.h"
#include "lint.h"
#include "read_file.h"
#include "sent.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QImage>
#include <QImageWriter>
#include <QJsonDocument>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <new>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace bwmcp {

namespace replay = bwcli::replay;
using namespace bw;

namespace {

QString q(std::string_view s) { return QString::fromUtf8(s.data(), qsizetype(s.size())); }

[[noreturn]] void refuse(const std::string& why) { throw Refused(why); }

// Actions an agent's steps may not name: the ones that read or write files
// or the Library, and the window's view.
bool agentMayTake(std::string_view action) {
    static const std::set<std::string_view> no = {"placeStamp", "saveToLibrary", "openReferenceImage",
                                                  "applyTextStyle", "view"};
    return !no.count(action);
}

// --- arguments

void onlyKeys(const QJsonObject& args, std::initializer_list<const char*> keys) {
    for (auto it = args.begin(); it != args.end(); ++it)
        if (std::none_of(keys.begin(), keys.end(), [&](const char* k) { return it.key() == QLatin1String(k); }))
            refuse("unknown argument \"" + it.key().toStdString() + "\"");
}

int intArg(const QJsonValue& v, const std::string& what, int lo, int hi) {
    const double d = v.toDouble(lo - 1.0);
    if (!v.isDouble() || d != double(int(std::clamp(d, -1e9, 1e9))) || d < lo || d > hi)
        refuse(what + " must be a whole number " + std::to_string(lo) + " to " + std::to_string(hi));
    return int(d);
}

// "region": [x0, y0, x1, y1], corners included, on the canvas; all of it
// when left out.
CellRect regionArg(const QJsonObject& args, const LayerStack& stack) {
    if (!args.contains("region"))
        return stack.canvasRect();
    const QJsonArray a = args["region"].toArray();
    if (a.size() != 4)
        refuse("\"region\" must be [x0, y0, x1, y1], corners included");
    int v[4];
    for (int i = 0; i < 4; ++i)
        v[i] = intArg(a[i], "\"region\"", 0, (i % 2 ? stack.height() : stack.width()) - 1);
    return CellRect::fromCorners(v[0], v[1], v[2], v[3]);
}

// A layer by its name or its id.
const Layer* layerArg(const QJsonValue& v, const LayerStack& stack) {
    if (v.isDouble()) {
        if (const Layer* l = stack.find(LayerId(intArg(v, "a layer's id", 1, 1'000'000'000))))
            return l;
        refuse("no layer has that id");
    }
    if (!v.isString())
        refuse("a layer is named by its name or its id, a whole number");
    const std::string name = trimmedLayerName(v.toString().toStdString());
    const Layer* found = nullptr;
    for (const Layer& l : stack.layers())
        if (trimmedLayerName(l.props.name) == name) {
            if (found)
                refuse("more than one layer has that name; use the layer's id");
            found = &l;
        }
    if (!found)
        refuse("no layer has that name");
    return found;
}

void requireRevision(const State& s, const QJsonObject& args) {
    if (!args.contains("revision"))
        return;
    if (args["revision"].toString().toStdString() != s.revision)
        refuse("the piece changed since that revision; it is now at revision " + s.revision +
               ". Read what you are changing again, then retry");
}

// --- results

QJsonObject textResult(const QString& text) {
    return {{"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", text}}}}, {"isError", false}};
}

QJsonObject jsonResult(const QJsonObject& o) {
    return textResult(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
}

// --- edits

// One line for the undo step's name: no control characters, a fair length.
QString plainLabel(const QString& s) {
    QString out;
    for (const QChar c : s.simplified())
        if (c.isPrint())
            out += c;
    return out.left(60).trimmed();
}

// Whether a layer is one an agent's edits leave alone: a locked one, or a
// generator's, whose cells are its program's.
bool kept(const Layer& l) { return l.props.locked || l.props.kind == LayerKind::Generator; }

[[noreturn]] void refuseKept(const Layer& l) {
    refuse("the layer \"" + l.props.name + "\" is " + (l.props.locked ? "locked" : "a generator's") +
           ", and the edit would change it");
}

// Whether the piece is one an edit, or the lint, gets through in time.
void requireSize(const project::Project& p) {
    if (std::size_t(p.layers.width()) * std::size_t(p.layers.height()) > kMaxEditCells)
        refuse("the canvas would hold more than " + std::to_string(kMaxEditCells) + " cells, the most an agent can work on");
}

// Checked after each step, so a call can't first use the memory.
void requireRoom(const project::Project& p) {
    requireSize(p);
    if (p.layers.size() > project::kMaxLayers)
        refuse("the piece would have more than " + std::to_string(project::kMaxLayers) + " layers");
    std::size_t cells = 0;
    for (const Layer& l : p.layers.layers())
        cells += std::size_t(l.width()) * std::size_t(l.height());
    if (cells > project::kMaxTotalCells)
        refuse("the piece's layers would hold more cells than a project can");
}

// What every edit has to leave as it was: each locked or generator layer,
// whole and in its order among them, and the project's other files (a
// generator's program is one). No generator layer may be new.
void requireKept(const project::Project& before, const project::Project& after) {
    std::optional<std::size_t> last;
    for (const Layer& l : before.layers.layers()) {
        if (!kept(l))
            continue;
        const std::optional<std::size_t> i = after.layers.indexOf(l.props.id);
        if (!i || !(l == after.layers[*i]) || (last && *i < *last))
            refuseKept(l);
        last = i;
    }
    for (const Layer& l : after.layers.layers()) {
        const Layer* old = before.layers.find(l.props.id);
        if (l.props.kind == LayerKind::Generator && !old)
            refuse("an edit can't make a generator layer");
        if (old && old->props.name == l.props.name)
            continue;
        const QString name = q(l.props.name);
        if (std::size_t(name.size()) > kMaxNameLength || std::any_of(name.begin(), name.end(), [](QChar c) { return c.category() == QChar::Other_Control; }))
            refuse("a layer name is at most " + std::to_string(kMaxNameLength) + " characters, none of them a control character");
    }
    if (before.files != after.files)
        refuse("an edit can't change the files kept in the project");
}

// Applies the steps to the piece as one undo step.
QJsonObject edit(Piece& piece, const QJsonObject& args, const QJsonArray& given, const QString& label) {
    piece.requireEditable();
    const State was = piece.state();
    requireRevision(was, args);
    if (given.isEmpty() || given.size() > kMaxSteps)
        refuse("a call takes 1 to " + std::to_string(kMaxSteps) + " steps");
    QJsonArray steps;
    for (qsizetype i = 0; i < given.size(); ++i) {
        QJsonObject o = given[i].toObject();
        const std::string where = "step " + std::to_string(i + 1);
        if (!given[i].isObject())
            refuse(where + " must be an object");
        for (const char* key : {"capture", "screenshot"})
            if (o.contains(QLatin1String(key)))
                refuse(where + ": \"" + key + "\" is for steps files; use the render tool");
        if (!o.contains("name"))
            o["name"] = QStringLiteral("edit-%1").arg(i + 1);
        steps.append(o);
    }
    steps::Script script;
    try {
        const QJsonObject file{{"version", 1}, {"start", QJsonObject{{"blank", QJsonArray{1, 1}}}}, {"steps", steps}};
        script = steps::parse(QJsonDocument(file).toJson(QJsonDocument::Compact).toStdString());
    } catch (const steps::StepsError& e) {
        refuse(e.what());
    }
    requireSize(was.project);
    for (const steps::Step& st : script.steps) {
        if (!agentMayTake(st.action) || st.stylePreset)
            refuse(steps::stepLabel(st) + ": " + st.action + " isn't open to an agent");
        if (!st.files.empty())
            refuse(steps::stepLabel(st) + ": \"" + st.files.front().key + "\" names a file, and an agent's steps read none");
    }
    QElapsedTimer clock;
    clock.start();
    const auto inTime = [&] {
        if (clock.elapsed() > kMaxSeconds * 1000)
            refuse("the edit takes longer than " + std::to_string(kMaxSeconds) + " seconds; split it over more calls");
    };
    const replay::Observer guard = [&](const replay::Moment& m) {
        inTime();
        if (!m.before) {
            requireRoom(m.project);
            return;
        }
        const std::string& a = m.step.action;
        const Layer* l = was.project.layers.find(m.active);
        if (l && kept(*l) && (a == "raiseLayer" || a == "lowerLayer" || a == "deleteLayer" ||
                              a == "layerProperties" || a == "bakeLayer"))
            refuseKept(*l);
    };
    replay::From from;
    from.active = was.active;
    from.selection = was.selection;
    from.captures = false;
    from.tick = inTime;
    replay::Outcome out;
    try {
        out = replay::run(script, was.project, guard, from);
    } catch (const bwcli::Failure& f) {
        refuse(f.message);
    }
    // "light" is a Tool Option of the call, as the others are
    out.project.light = was.project.light;
    requireKept(was.project, out.project);

    QJsonArray notes;
    for (const std::string& n : out.notes)
        notes.append(q(n));
    QJsonObject result;
    if (const Layer* l = out.project.layers.find(out.active))
        result["last_active_layer"] = QJsonObject{{"id", qint64(l->props.id)}, {"name", q(l->props.name)}};
    if (out.project == was.project) {
        result["changed"] = false;
    } else {
        // the person's active layer and selection stay theirs; a selection
        // on a canvas of another size is the one the steps moved with it
        const bool resized = out.project.layers.width() != was.project.layers.width() ||
                             out.project.layers.height() != was.project.layers.height();
        const LayerId active = out.project.layers.find(was.active) ? was.active : out.active;
        const Selection selection = !resized ? was.selection : was.selection.empty() ? Selection() : out.selection;
        piece.apply(std::move(out.project), active, selection, "Agent: " + label.toStdString());
        result["changed"] = true;
        result["undo_step"] = "Agent: " + label;
    }
    result["revision"] = q(piece.state().revision);
    if (!notes.isEmpty())
        result["notes"] = notes;
    return jsonResult(result);
}

// --- tools

QJsonObject getDocument(Piece& piece, const QJsonObject& args) {
    onlyKeys(args, {});
    const State s = piece.state();
    const project::Project& p = s.project;
    QJsonArray palette;
    for (const Rgb& c : p.palette.value_or(kPalette)) {
        char hex[8];
        std::snprintf(hex, sizeof hex, "#%02x%02x%02x", c.r, c.g, c.b);
        palette.append(QLatin1String(hex));
    }
    QJsonArray layers;
    for (const Layer& l : p.layers.layers()) {
        QJsonObject o{{"id", qint64(l.props.id)},
                      {"name", q(l.props.name)},
                      {"type", q(layerKindName(l.props.kind))},
                      {"visible", l.props.visible},
                      {"locked", l.props.locked},
                      {"alpha_locked", l.props.alphaLocked},
                      {"at", QJsonArray{l.props.x, l.props.y}},
                      {"size", QJsonArray{l.width(), l.height()}}};
        if (l.props.mode != LayerMode::Normal)
            o["mode"] = q(layerModeName(l.props.mode));
        layers.append(o);
    }
    QJsonValue selection;  // null
    if (const CellRect r = s.selection.bounds(); !r.empty())
        selection = QJsonArray{r.x, r.y, r.x + r.width - 1, r.y + r.height - 1};
    return jsonResult({{"revision", q(s.revision)},
                       {"file", s.file.empty() ? QJsonValue() : QJsonValue(q(s.file))},
                       {"unsaved_changes", s.modified},
                       {"size", QJsonArray{p.layers.width(), p.layers.height()}},
                       {"target", q(targetName(p.target))},
                       {"irc_colours", ircColourCount(p.ircColours)},
                       {"irc_line_budget_bytes", qint64(p.ircBudget.bytes)},
                       {"ice_colours", p.ice},
                       {"encoding", p.ansEncoding == TextEncoding::Utf8 ? "utf-8" : "cp437"},
                       {"palette", palette},
                       {"layers_bottom_first", layers},
                       {"active_layer", qint64(s.active)},
                       {"selection", selection}});
}

// What the canvas shows, or one layer alone, whether it is visible or not.
Canvas shown(const project::Project& p, const QJsonObject& args) {
    CompositeOptions o;
    o.ice = p.ice;
    if (!args.contains("layer"))
        return flatten(p.layers, o);
    const LayerId id = layerArg(args["layer"], p.layers)->props.id;
    LayerStack one = p.layers;
    for (const Layer& l : p.layers.layers())
        if (l.props.id != id)
            one.remove(l.props.id);
    one[0].props.visible = true;
    one[0].props.mode = LayerMode::Normal;
    return flatten(one, o);
}

QJsonObject getCells(Piece& piece, const QJsonObject& args) {
    onlyKeys(args, {"layer", "region"});
    const State s = piece.state();
    const LayerStack& stack = s.project.layers;
    const CellRect r = regionArg(args, stack);
    if (r.width * r.height > kMaxReadCells)
        refuse("the region is " + std::to_string(r.width * r.height) + " cells; a call reads up to " +
               std::to_string(kMaxReadCells) + ", so give a smaller \"region\"");
    std::string runs;
    if (args.contains("layer")) {
        const Layer* l = layerArg(args["layer"], stack);
        if (l->props.kind == LayerKind::Reference)
            refuse("a reference layer holds a picture, not cells");
        runs = steps::cellRuns(layerCanvas(*l, stack.width(), stack.height()), r, false);
    } else {
        runs = steps::cellRuns(shown(s.project, args), r, true);
    }
    return jsonResult({{"revision", q(s.revision)},
                       {"region", QJsonArray{r.x, r.y, r.x + r.width - 1, r.y + r.height - 1}},
                       {"cells", QJsonDocument::fromJson(QByteArray::fromStdString(runs)).array()}});
}

QJsonObject render(Piece& piece, const QJsonObject& args) {
    onlyKeys(args, {"layer", "region", "scale"});
    const State s = piece.state();
    const CellRect r = regionArg(args, s.project.layers);
    const int scale = args.contains("scale") ? intArg(args["scale"], "\"scale\"", 1, 4) : 1;
    AnsiDocument spacing;
    spacing.sauce = s.project.sauce;
    const int gw = glyphWidth(spacing);
    const BitmapFont& font = vgaFont();
    if ((long long)(r.width) * gw * scale * r.height * font.height * scale > kMaxImagePixels)
        refuse("the image would be over " + std::to_string(kMaxImagePixels) +
               " pixels; give a smaller \"region\" or \"scale\"");
    if (args.contains("layer") && layerArg(args["layer"], s.project.layers)->props.kind == LayerKind::Reference)
        refuse("a reference layer's picture isn't drawn for an agent");
    const Canvas all = shown(s.project, args);
    Canvas part(r.width, r.height);
    for (int y = 0; y < r.height; ++y)
        for (int x = 0; x < r.width; ++x)
            part.at(x, y) = all.at(r.x + x, r.y + y);
    const QImage image = renderCanvas(part, gw, scale, font, s.project.palette.value_or(kPalette));
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, "png");
    if (!writer.write(image))
        refuse("the PNG could not be made: " + writer.errorString().toStdString());
    return {{"content",
             QJsonArray{QJsonObject{{"type", "image"}, {"data", QString::fromLatin1(png.toBase64())}, {"mimeType", "image/png"}},
                        QJsonObject{{"type", "text"}, {"text", q("revision " + s.revision)}}}},
            {"isError", false}};
}

QJsonObject applySteps(Piece& piece, const QJsonObject& args) {
    onlyKeys(args, {"steps", "label", "revision"});
    const QString label = plainLabel(args["label"].toString());
    return edit(piece, args, args["steps"].toArray(), label.isEmpty() ? QStringLiteral("apply steps") : label);
}

QJsonObject addLayer(Piece& piece, const QJsonObject& args) {
    onlyKeys(args, {"name", "cells", "ansi", "at", "above", "below", "opaque", "revision"});
    const QString name = args["name"].toString();
    if (name.trimmed().isEmpty())
        refuse("the layer needs a \"name\"");
    QJsonObject step{{"action", "addLayer"}, {"rename", name}};
    for (const char* key : {"cells", "ansi", "at", "above", "below", "opaque"})
        if (args.contains(QLatin1String(key)))
            step[QLatin1String(key)] = args[QLatin1String(key)];
    return edit(piece, args, QJsonArray{step}, plainLabel("add layer " + name));
}

QJsonObject setCells(Piece& piece, const QJsonObject& args) {
    onlyKeys(args, {"layer", "cells", "revision"});
    if (!args.contains("layer"))
        refuse("name the \"layer\" to change");
    const QJsonObject pick{{"action", "setActiveLayer"}, {"layer", args["layer"]}};
    const QJsonObject set{{"action", "setCells"}, {"cells", args["cells"]}};
    return edit(piece, args, QJsonArray{pick, set}, QStringLiteral("set cells"));
}

QJsonObject check(Piece& piece, const QJsonObject& args) {
    onlyKeys(args, {});
    const State s = piece.state();
    const project::Project& p = s.project;
    requireSize(p);
    bwcli::LintCliOptions o;
    o.target = p.target;
    o.colours = sentIrcColours(p.target, p.ircColours);
    const lint::LintReport report =
        bwcli::lintDocument(richTarget(p.target) ? bwcli::sentDocument(p) : project::toAnsi(p), o);
    QJsonObject lint = QJsonDocument::fromJson(QByteArray::fromStdString(bwcli::lintJson(report))).object();
    const QJsonArray findings = lint["findings"].toArray();
    if (findings.size() > kMaxFindings) {
        QJsonArray first;
        for (int i = 0; i < kMaxFindings; ++i)
            first.append(findings[i]);
        lint["findings"] = first;
        lint["findings_left_out"] = findings.size() - kMaxFindings;
    }
    // the lines as export --irc writes them; "line" counts from the first
    // one sent, since the blank rows above the art aren't
    std::vector<std::string> lines;
    std::size_t longest = 0;
    for (irc::Line& l : irc::exportLines(bwcli::sentDocument(p, o.colours).canvas)) {
        longest = std::max(longest, irc::txtSentBytes(l.text, p.ircBudget.bytes));
        lines.push_back(std::move(l.text));
    }
    QJsonArray over;
    for (const auto& l : irc::txtOverBudget(lines, p.ircBudget.bytes))
        over.append(QJsonObject{{"line", l.line}, {"bytes", qint64(l.bytes)}});
    return jsonResult({{"revision", q(s.revision)},
                       {"clean", report.clean()},
                       {"lint", lint},
                       {"irc", QJsonObject{{"budget_bytes", qint64(p.ircBudget.bytes)},
                                           {"lines", qint64(lines.size())},
                                           {"longest_bytes", qint64(longest)},
                                           {"over_budget", over}}}});
}

QJsonObject undo(Piece& piece, const QJsonObject& args) {
    onlyKeys(args, {});
    piece.requireEditable();
    piece.undo();
    return jsonResult({{"undone", true}, {"revision", q(piece.state().revision)}});
}

QJsonObject save(Piece& piece, const QJsonObject& args) {
    onlyKeys(args, {});
    piece.requireEditable();
    return textResult(q(piece.save()));
}

struct Tool {
    const char* name;
    std::function<QJsonObject(Piece&, const QJsonObject&)> call;
    const char* what;
    QJsonObject properties;
    QJsonArray required;
    bool edits;
};

QJsonObject described(QJsonObject schema, const QString& what) {
    schema["description"] = what;
    return schema;
}

const std::vector<Tool>& tools() {
    static const std::vector<Tool> all = [] {
        // the keys a step takes, described once (steps::stepSchema)
        const QJsonObject step =
            QJsonDocument::fromJson(QByteArray::fromStdString(steps::stepSchema(agentMayTake))).object();
        const QJsonObject keys = step["properties"].toObject();
        std::string vocabulary =
            "The edits, in order, each applied as the editor's own tool applies it. A step starts from the person's "
            "active layer, selection and default Tool Options, so name the layer first with setActiveLayer. A call "
            "may not change a locked layer or a generator layer, or read a file (a style or font \"file\" or "
            "\"tdf\"). Points are [x, y] cells from 0, or for halfBlock, line, rectangle, ellipse, fill and "
            "eyedropper pixels, two rows to a cell row. Keys by action:\n\n";
        for (const steps::HelpSection& h : steps::helpSections())
            if (std::any_of(h.actions.begin(), h.actions.end(), agentMayTake))
                vocabulary += h.text;
        vocabulary += "\n";
        vocabulary += steps::optionsHelp();
        const QJsonObject region = described(keys["rect"].toObject(), "[x0, y0, x1, y1], corners included; all of the canvas if left out");
        const QJsonObject revision{{"type", "string"},
                                   {"description", "the revision the edit is based on; it is refused if the piece has changed since"}};
        const QJsonObject layer = keys["layer"].toObject();
        return std::vector<Tool>{
            {"get_document", getDocument,
             "The open piece: size in cells, target (ansi, irc or micron), palette, layers from the bottom up, active "
             "layer, selection and revision. Call this first.",
             {}, {}, false},
            {"get_cells", getCells,
             "The cells of a region, of what the canvas shows or of one layer, as runs [x, y, \"text\", fg, bg, "
             "attributes], which set_cells and add_layer take too. fg and bg are palette indices 0-15 or \"#rrggbb\". "
             "Transparent cells, and blank black ones of the canvas, are left out. At most 10000 cells a call.",
             {{"layer", described(layer, "a layer's name or id; the whole canvas if left out")}, {"region", region}}, {}, false},
            {"render", render,
             "A PNG of the canvas, a region of it, or one layer alone on black. Look at your work with this after an "
             "edit. A cell is 8 x 16 pixels at scale 1; at most 4 million pixels.",
             {{"layer", described(layer, "draw this layer alone: its name or id")},
              {"region", region},
              {"scale", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 4}}}},
             {}, false},
            {"apply_steps", applySteps,
             "Applies editing steps (brushes, shapes, fills, text, selection, layer, canvas and palette operations) as "
             "one undo step. If any step is refused, nothing changes.",
             {{"steps", QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", kMaxSteps}, {"items", step},
                                    {"description", q(vocabulary)}}},
              {"label", QJsonObject{{"type", "string"}, {"description", "what the edit is, for the undo list"}}},
              {"revision", revision}},
             {"steps"}, true},
            {"add_layer", addLayer,
             "Adds a named layer the size of the canvas holding \"cells\" or \"ansi\" (one of them), as one undo step. "
             "Cells you leave out stay transparent, so the layers below show through.",
             {{"name", QJsonObject{{"type", "string"}, {"description", "a name no other layer has"}}},
              {"cells", keys["cells"]},
              {"ansi", keys["ansi"]},
              {"at", described(keys["at"].toObject(), "where the top left of \"ansi\" goes; [0, 0] if left out")},
              {"above", described(keys["above"].toObject(), "put it just above this layer (name or id); above the active layer if left out")},
              {"below", described(keys["below"].toObject(), "put it just below this layer (name or id)")},
              {"opaque", described(keys["opaque"].toObject(), "keep the blank cells of \"ansi\" as black instead of transparent")},
              {"revision", revision}},
             {"name"}, true},
            {"set_cells", setCells,
             "Writes cells on one layer as one undo step: runs [x, y, \"text\", fg, bg, attributes], or [x, y, n] to "
             "clear n cells.",
             {{"layer", described(layer, "the layer's name or id")}, {"cells", keys["cells"]}, {"revision", revision}},
             {"layer", "cells"}, true},
            {"check", check,
             "The lint's findings (shading, banding and cells the target can't hold) and each IRC line's size against "
             "the piece's byte budget.",
             {}, {}, false},
            {"undo", undo, "Takes back your own last change, while it is still the newest change to the piece.", {}, {}, true},
            {"save", save, "Saves the piece to the file it is open from. It can't save anywhere else.", {}, {}, true},
        };
    }();
    return all;
}

} // namespace

QJsonArray toolList() {
    QJsonArray list;
    for (const Tool& t : tools()) {
        QJsonObject schema{{"type", "object"}, {"properties", t.properties}, {"additionalProperties", false}};
        if (!t.required.isEmpty())
            schema["required"] = t.required;
        list.append(QJsonObject{{"name", t.name},
                                {"description", t.what},
                                {"inputSchema", schema},
                                {"annotations", QJsonObject{{"readOnlyHint", !t.edits}, {"openWorldHint", false}}}});
    }
    return list;
}

QJsonObject toolError(const std::string& why) {
    QJsonObject r = textResult(q(why));
    r["isError"] = true;
    return r;
}

QJsonObject callTool(Piece& piece, const QString& name, const QJsonObject& arguments) {
    try {
        for (const Tool& t : tools())
            if (name == QLatin1String(t.name))
                return t.call(piece, arguments);
        return toolError("no tool has that name");
    } catch (const Refused& r) {
        return toolError(r.what());
    } catch (const bwcli::Failure& f) {
        return toolError(f.message);
    } catch (const std::bad_alloc&) {
        return toolError("not enough memory for that");
    } catch (const std::exception& e) {
        return toolError(e.what());
    }
}

} // namespace bwmcp
