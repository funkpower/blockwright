#include "blockwright/steps.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

namespace bw::steps {

const std::vector<HelpSection>& helpSections() {
    static const std::vector<HelpSection> all = {
        {{"shade", "rampShade", "form", "soft", "despeckle", "smudge", "glyph", "colorize", "outline", "rimLight", "glow", "bevel", "crease", "texture", "spray"},
         R"(  tool strokes   shade rampShade form soft despeckle smudge glyph colorize
                 outline rimLight glow bevel crease texture spray:
                 "points": [[x, y], ...]
                 (cells; [x, y, pressure] for a pressure of 0-1,
                 which scales what "pressure" says; 1 when left out)
)"},
        {{"halfBlock", "line", "rectangle", "ellipse", "fill", "eyedropper"},
         R"(  half-block     halfBlock: "points" (pixels); line, rectangle, ellipse:
                 "from", "to" (pixels); fill, eyedropper: "at" (a pixel)
                 and "sampleMerged" (below)
)"},
        {{"clone"},
         R"(  clone          the Clone Stamp: "source": [x, y] (a cell, the one
                 Ctrl+click sets, set before the stroke and held for later
                 clone steps), "points" (cells, as a stroke's), "aligned"
                 (below). A stroke needs a source, on its own step or an
                 earlier clone step; a step with a source and no points
                 only sets it. Either button copies the same
)"},
        {{"gradient"},
         R"(  gradient       "from", "to" (cells)
)"},
        {{"frame"},
         R"(  frame          the Frame tool: "from", "to" (cells), the corners of the
                 drag; the style (below) drawn to fit, grown to its minimum
                 size away from "from" when the drag is smaller; the right
                 button erases the cells it would cover
)"},
        {{"text"},
         R"(  text           the Text tool: "at" (a cell), "text" (as typed, not
                 NFC-composed, 1-4096 characters; "\n" is Enter, any
                 other control character, U+0000-U+001F, U+007F or
                 U+0080-U+009F, is refused): a click at "at",
                 off every visible, unlocked text layer (a click on one
                 would edit it and is refused), then the text typed
                 there, making a new live text layer "Text N" above the
                 active layer and making it active. Its settings are the
                 Text tool's, set by "textOptions" (below). A step with
                 "textOptions" and no "at" sets them as Tool Options
                 does: on the active text layer's settings, which become
                 the defaults, and on the layer unless it is locked;
                 settings it already shows change nothing
)"},
        {{"editText"},
         R"(  editText       "text" (as the text step's): the active live text
                 layer's whole text replaced, in its own settings; a
                 locked or hidden layer, or one that isn't live text, is
                 refused, and the text it has already changes nothing
)"},
        {{"applyTextStyle"},
         R"(  applyTextStyle "style": a bundled Library text style's name ("chrome",
                 its file's name under the library's text-styles/) or
                 {"file": "my.style.json"} (a Library text style file,
                 up to 1 MiB, read strictly): the style put on the active
                 layer, as the Library dock does. The layer must be live
                 text, cells or pixels; a style that needs iCE colours is
                 refused when they are off, and the style the layer has
                 already changes nothing
)"},
        {{"openReferenceImage"},
         R"(  openReferenceImage
                 "file": a PNG or JPEG picture (up to 256 MiB), kept byte
                 for byte; any other format is refused (save it as a
                 PNG). File > Open Reference Image...: a new reference
                 layer "Reference N" on top of the stack, made active,
                 the canvas's width in pixels across with its aspect kept
                 (a JPEG turned as its EXIF orientation says). A PNG over
                 2^26 pixels is refused, as the editor refuses to decode
                 it. Captures don't show it: the .ans holds cells, and a
                 reference layer is only a guide to draw over
)"},
        {{"keyboard"},
         R"(  keyboard       "at" (a cell), "text" (NFC-composed, as typing is; a
                 newline starts the next row at the "at" column). What
                 may be typed follows the start's target and .ans
                 encoding, not --output-encoding: under IRC or UTF-8 any
                 cluster a UTF-8 .ans holds, wide ones as a pair; under
                 ANSI with CP437 only CP437 glyphs. Each line is typed as
                 one commit: a line of combining marks alone joins the
                 character before "at"; a line that starts with a mark
                 and has more after it is refused, as the editor does
)"},
        {{"move"},
         R"(  move           "by": [dx, dy], the active layer's offset (canvas pixels
                 for a reference layer's picture); a locked or hidden
                 layer is refused
)"},
        {{"select", "selectAll", "deselect", "moveSelection", "copy", "cut", "deleteSelection", "paste", "flipHorizontal", "flipVertical", "rotateClockwise", "rotateCounterClockwise"},
         R"(  selection      select "rect": [x0, y0, x1, y1] (corners included),
                 selectAll, deselect, moveSelection "by": [dx, dy], copy,
                 cut, deleteSelection, paste "at" (a cell), flipHorizontal,
                 flipVertical, rotateClockwise, rotateCounterClockwise
)"},
        {{"placeStamp", "saveToLibrary"},
         R"(  library        placeStamp "stamp" (a Library stamp's name), "at" (a
                 cell), "library": "bundled" | "user" (needed only when
                 both hold the name): the stamp placed as the Library
                 dock places it, in transparent paste mode for that
                 stamp only, and committed as a paste. The user library
                 is --user-library's and what earlier steps saved.
                 saveToLibrary "stamp" (a name of CP437 glyphs),
                 "category", "tags": [...] (optional): Selection > Save
                 to Library..., the selected cells as the canvas shows
                 them saved as a stamp in the user library, replacing
                 one of that name; a "category" naming one of its
                 collections saves into that collection's folder
)"},
        {{"setCells", "addLayer"},
         R"(  cells          setCells "cells": runs written on the active layer as one
                 edit: [x, y, "text", fg, bg, attributes], the text from
                 cell (x, y) along its row; [x, y, n] clears n cells. fg and
                 bg are 0-15 (7 and 0 when left out) or, under the IRC or
                 Micron target, "#rrggbb"; the attributes are letters: b
                 bold, i italic, u underline (IRC and Micron), k blink (iCE
                 colours off), t a clear other half (▀ and ▄ only, on a
                 pixels layer). A run past the canvas or off the layer is
                 refused.
                 addLayer: a new cells layer the canvas's size, made
                 active, just above the active layer or "above" or "below"
                 the layer named; "rename" names it (a name no layer has);
                 it holds "cells", as above, or "ansi", ANSI text in UTF-8
                 with its top left at "at" ([0, 0]), its blank cells left
                 transparent unless "opaque" is true. Text that runs off
                 the canvas is refused
)"},
        {{"newCellsLayer", "newPixelLayer", "deleteLayer", "raiseLayer", "lowerLayer", "setActiveLayer", "layerProperties", "bakeLayer"},
         R"(  layers         newCellsLayer, newPixelLayer (each above the active layer
                 and made active; "rename" names it, else Layer N),
                 deleteLayer, raiseLayer, lowerLayer, setActiveLayer
                 "layer" (a name, or an id as a whole number),
                 layerProperties "rename", "visible", "locked",
                 "alphaLocked", "mode": normal|charsOnly|
                 coloursOnly (refused on a pixels layer, as the Layers
                 dock disables its Mode items there); bakeLayer, no keys:
                 Layer > Bake Layer; a layer name is trimmed as Rename
                 Layer trims it, a blank one is refused, and a name
                 more than one layer has stops the replay (an id doesn't)
)"},
        {{"documentSettings"},
         R"(  document       documentSettings with at least one of "ice": bool (View >
                 iCE Colours), "letterSpacing9": bool (View > 9 px Letter
                 Spacing; a SAUCE record it makes is dated as a capture's
                 is), "target": ansi|irc|micron (Format > Target),
                 "ircColours": 16|99 (IRC in 16 Colours; the target must
                 be IRC, in the same step or already)
)"},
        {{"canvasSize", "cropToSelection", "trim"},
         R"(  canvas         canvasSize "size": [w, h] (1-400 by 1-5000 cells),
                 "anchor": top-left|top|top-right|left|centre|right|
                 bottom-left|bottom|bottom-right (top-left): Format >
                 Canvas Size..., applied as the dialog applies it; the
                 selection moves with the cells and is cut to the canvas;
                 cropToSelection, no keys: Format > Crop to Selection, the
                 canvas made the selection's rectangle, nothing selected
                 afterwards; refused when nothing is selected;
                 trim, no keys: Format > Trim, the blank rows and columns
                 cut from all four edges (a blank is a black space, as the
                 lint's blank-edge-rows); nothing to trim changes nothing
)"},
        {{"palette", "fitToPalette", "remapColours", "snapMicronColours", "snapIrc16Colours"},
         R"(  palette        palette "preset": cga|cga-yellow|xterm|windows|campbell|
                 mirc or "colours": [16 "#rrggbb"]: Colours > Palette,
                 the piece's palette, no cell changed; fitToPalette, the
                 same keys: Colours > Fit to Palette, every cells, pixels
                 and plain text layer mapped to the nearest entries, the
                 colours its style names too, a note counting the cells
                 that show another colour and the layers left;
                 remapColours "map": "3=11,11=3" (or 16 hex digits),
                 "scope": selection|layer|document (layer): Colours >
                 Remap Colours...; snapMicronColours, no keys: Colours >
                 Snap to Micron Colours, a Micron piece's RGB colours in
                 the selection (else the active layer) to the nearest
                 twelve-bit colour; snapIrc16Colours, no keys: Colours >
                 Snap to IRC 16 Colours, an IRC piece's RGB and extended
                 mIRC colours in the selection (else the active layer)
                 to the nearest of the 16
)"},
        {{"view"},
         R"(  view           the window's view, for blockwright --screenshot only:
                 "zoom" 1-8, "scrollTo" [x, y] (a cell on the canvas, put
                 at the view's top left), "ircFit", "ircPad",
                 "ircSwapShades" (booleans: View > IRC's Fit, Pad, Swap
                 Shades), "guides": none|80x25|80x40|80x50 (View >
                 Guides); at least one. This command has no window and
                 refuses a file with a view step (exit status 1)
)"},
    };
    return all;
}

std::string_view optionsHelp() {
    return R"(A tool step without points only sets Tool Options. Any step but a view,
canvasSize, cropToSelection, trim, palette, fitToPalette, remapColours,
snapMicronColours, snapIrc16Colours, bakeLayer, setCells, addLayer or
documentSettings step may set Tool Options, which hold for the steps after
it (but for "aligned", which only clone takes, "sampleMerged", which only
fill and eyedropper take, and "textOptions", which only text takes):

  "fg", "bg" 0-15 (7 on 0)   "size" 1-256 (1)   "tip" square|round
  "strength" 0-1 (1)         "light" N|NE|E|SE|S|SW|W|NW (NW)
  "pressure" none|size|strength (none): what a point's pressure scales
  "ramp" a name or [palette indices, dark to light] (fire)
  "symmetry" none|mirrorX|mirrorY|mirrorXY or
             {"mode": "radial", "folds": 2-8, "centre": [x, y]} (a cell
             on the canvas)
  "form" {"shape": dome|cylinder|plane, "rim": bool, "specular": bool,
          "backLight": bool, "openEdge": bool}
  "hardness" 0-1 (soft)      "outline" ramp|selection    "keepLint" bool
  "glyph" one printable character (no C0, DEL or C1 control)
  "filled" bool (rectangle, ellipse)
  "pencil" 4|8 (halfBlock)   "pasteMode" normal|transparent|under
  "gradient" {"shape": linear|radial, "banding": cells|bayer,
              "from": rung, "to": rung}
  "texture" {"kind": scales|foliage|hoard|brick|noise|strands, "density",
             "seed", "direction": N|NE|E|SE|S|SW|W|NW|stroke (S),
             "length": [shortest, longest] (strands; [5, 12], 3-40)}
  "spray" {"kind": stars|haze|smoke, "density", "seed"}
  "glow" {"reach": 1-6, "source": 1-8} (glow)
  "bevel" {"width": 1|2} (bevel)
  "crease" {"strength": 1|2, "inkTrough": bool} (crease)
  "frame" {"style": ID, "penColours": bool} (frame): ID is a bundled
             style's (single, double, heavy, bevel, dashed, hazard, ...;
             an unknown one is refused with the whole list), or
             {"file": "x.frame.json"}, a style file (up to 1 MiB) relative
             to the steps file; "penColours" recolours it to the pen
  "aligned" bool (on): the clone stamp's Aligned, which only a clone step
             takes. On, the first stroke after a "source" sets the
             distance every later stroke copies at; off, every stroke
             copies from the source again
  "sampleMerged" bool (off): Sample merged. Off, fill floods the active
             layer's pixels and the eyedropper picks from it (nothing
             from a transparent cell or pixel); on, both read every
             visible layer as the canvas shows it, and fill paints the
             region it found there into the active layer
  "textOptions" {"face": block|vga|mini (a bundled face) or
             {"tdf": "fonts/x.tdf", "font": NAME, "index": 0-255} (a
             TheDraw font: the .tdf file, the font's name in it, and its
             place in the file, needed only when two fonts share the
             name), "case": as-typed|capitals, "letterSpacing",
             "lineSpacing" 0-64,
             "align": left|centre|right, "wrap" 0-65535 (0 for none),
             "colour" 0-15, "bigStyle": none|shadow|3d|outline|block|
             rainbow, "bigColours" [1 to 16 of 0-15]}: the Text tool's
             settings, which only a text step takes; each key optional,
             the rest kept. As in Tool Options, a big style picked puts
             its own colours in and draws in the block face, so under one
             "face" other than block and "colour" are refused, and
             "bigColours" needs one. A TheDraw font's file is copied
             into the project (fonts/<sha256>.tdf) when a layer is set in
             it, so a --project capture draws without the steps file's
             fonts. A file that isn't a TheDraw font stops the replay,
             naming the step; a name it doesn't hold (or that two of its
             fonts share, with no "index") and an index past its fonts or
             naming another font stop it naming the step and listing the
             fonts the file holds; and a step that would leave the text
             layers using over 16 font files, more than a project holds,
             stops it naming the step
)";
}

namespace {

// The JSON Schema of every key some action takes and of every Tool Option,
// by name ("size" is canvasSize's pair and the brush size).
struct KeySchema {
    std::string_view key, schema;
};
constexpr KeySchema kKeySchemas[] = {
    {"points", R"({"type":"array","items":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":3}})"},
    {"button", R"({"enum":["left","right"]})"},
    {"source", R"({"type":"array","items":{"type":"integer"},"minItems":2,"maxItems":2})"},
    {"aligned", R"({"type":"boolean"})"},
    {"at", R"({"type":"array","items":{"type":"integer"},"minItems":2,"maxItems":2})"},
    {"sampleMerged", R"({"type":"boolean"})"},
    {"text", R"({"type":"string"})"},
    {"textOptions", R"({"type":"object"})"},
    {"style", R"({"type":["string","object"]})"},
    {"by", R"({"type":"array","items":{"type":"integer"},"minItems":2,"maxItems":2})"},
    {"rect", R"({"type":"array","items":{"type":"integer"},"minItems":4,"maxItems":4,"description":"[x0, y0, x1, y1], corners included"})"},
    {"to", R"({"type":"array","items":{"type":"integer"},"minItems":2,"maxItems":2})"},
    {"rename", R"({"type":"string"})"},
    {"layer", R"({"type":["string","integer"],"description":"a layer's name, or its id"})"},
    {"above", R"({"type":["string","integer"],"description":"a layer's name, or its id"})"},
    {"below", R"({"type":["string","integer"],"description":"a layer's name, or its id"})"},
    {"cells", R"({"type":"array","minItems":1,"items":{"type":"array","minItems":3,"maxItems":6},"description":"runs: [x, y, \"text\", fg, bg, attributes], or [x, y, n] to clear n cells"})"},
    {"ansi", R"({"type":"string","description":"ANSI text: SGR colours, a line break per row, in UTF-8"})"},
    {"opaque", R"({"type":"boolean"})"},
    {"visible", R"({"type":"boolean"})"},
    {"locked", R"({"type":"boolean"})"},
    {"alphaLocked", R"({"type":"boolean"})"},
    {"mode", R"({"enum":["normal","charsOnly","coloursOnly"]})"},
    {"ice", R"({"type":"boolean"})"},
    {"letterSpacing9", R"({"type":"boolean"})"},
    {"target", R"({"enum":["ansi","irc","micron"]})"},
    {"ircColours", R"({"enum":[16,99]})"},
    {"file", R"({"type":"string"})"},
    {"size", R"({"anyOf":[{"type":"integer","minimum":1,"maximum":256},{"type":"array","items":{"type":"integer"},"minItems":2,"maxItems":2}],"description":"Tool Options: the brush size; canvasSize: [w, h]"})"},
    {"anchor", R"({"enum":["top-left","top","top-right","left","centre","right","bottom-left","bottom","bottom-right"]})"},
    {"preset", R"({"enum":["cga","cga-yellow","xterm","windows","campbell","mirc"]})"},
    {"colours", R"({"type":"array","items":{"type":"string"},"minItems":16,"maxItems":16})"},
    {"map", R"({"type":"string"})"},
    {"scope", R"({"enum":["selection","layer","document"]})"},
    {"zoom", R"({"type":"integer","minimum":1,"maximum":8})"},
    {"scrollTo", R"({"type":"array","items":{"type":"integer"},"minItems":2,"maxItems":2})"},
    {"ircFit", R"({"type":"boolean"})"},
    {"ircPad", R"({"type":"boolean"})"},
    {"ircSwapShades", R"({"type":"boolean"})"},
    {"guides", R"({"enum":["none","80x25","80x40","80x50"]})"},
    {"stamp", R"({"type":"string"})"},
    {"library", R"({"enum":["bundled","user"]})"},
    {"category", R"({"type":"string"})"},
    {"tags", R"({"type":"array","items":{"type":"string"}})"},
    {"fg", R"({"type":"integer","minimum":0,"maximum":15})"},
    {"bg", R"({"type":"integer","minimum":0,"maximum":15})"},
    {"tip", R"({"enum":["square","round"]})"},
    {"strength", R"({"type":"number","minimum":0,"maximum":1})"},
    {"pressure", R"({"enum":["none","size","strength"]})"},
    {"light", R"({"enum":["N","NE","E","SE","S","SW","W","NW"]})"},
    {"ramp", R"({"type":["string","array"]})"},
    {"symmetry", R"({"type":["string","object"]})"},
    {"form", R"({"type":"object"})"},
    {"hardness", R"({"type":"number","minimum":0,"maximum":1})"},
    {"outline", R"({"enum":["ramp","selection"]})"},
    {"keepLint", R"({"type":"boolean"})"},
    {"glyph", R"({"type":"string"})"},
    {"filled", R"({"type":"boolean"})"},
    {"pencil", R"({"enum":[4,8]})"},
    {"gradient", R"({"type":"object"})"},
    {"texture", R"({"type":"object"})"},
    {"spray", R"({"type":"object"})"},
    {"glow", R"({"type":"object"})"},
    {"bevel", R"({"type":"object"})"},
    {"crease", R"({"type":"object"})"},
    {"frame", R"({"type":"object"})"},
    {"pasteMode", R"({"enum":["normal","transparent","under"]})"},
    {"from", R"({"type":"array","items":{"type":"integer"},"minItems":2,"maxItems":2})"},
};

} // namespace

std::string stepSchema(const std::function<bool(std::string_view)>& takes) {
    QJsonObject properties{
        {"name", QJsonObject{{"type", "string"}, {"description", "1-64 of a-z 0-9 - _; optional here"}}}};
    const auto add = [&](std::string_view key) {
        const auto* k = std::find_if(std::begin(kKeySchemas), std::end(kKeySchemas),
                                     [&](const KeySchema& s) { return s.key == key; });
        properties[QString::fromUtf8(key.data(), qsizetype(key.size()))] =
            k == std::end(kKeySchemas)
                ? QJsonObject{}
                : QJsonDocument::fromJson(QByteArray(k->schema.data(), qsizetype(k->schema.size()))).object();
    };
    QJsonArray names;
    for (const std::string_view action : actions()) {
        if (!takes(action))
            continue;
        names.append(QString::fromUtf8(action.data(), qsizetype(action.size())));
        for (const std::string_view key : actionKeysOf(action))
            add(key);
    }
    for (const std::string_view key : optionKeys())
        add(key);
    properties["action"] = QJsonObject{{"enum", names}};
    return QJsonDocument(QJsonObject{{"type", "object"},
                                     {"properties", properties},
                                     {"required", QJsonArray{"action"}},
                                     {"additionalProperties", false}})
        .toJson(QJsonDocument::Compact)
        .toStdString();
}

} // namespace bw::steps
