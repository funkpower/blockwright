#include "blockwright/layer.h"

#include "blockwright/halfblock.h"
#include "blockwright/ramp.h"
#include "blockwright/style_draw.h"

#include <QString>

#include <algorithm>
#include <array>
#include <climits>
#include <map>
#include <set>
#include <unordered_map>

namespace bw {

namespace {

constexpr std::array<std::pair<LayerKind, std::string_view>, 5> kKindNames = {{
    {LayerKind::Cells, "cells"},
    {LayerKind::Pixels, "pixels"},
    {LayerKind::Text, "text"},
    {LayerKind::Generator, "generator"},
    {LayerKind::Reference, "reference"},
}};
constexpr std::array<std::pair<LayerMode, std::string_view>, 3> kModeNames = {{
    {LayerMode::Normal, "normal"},
    {LayerMode::CharsOnly, "chars-only"},
    {LayerMode::ColoursOnly, "colours-only"},
}};

template <typename E, std::size_t N>
std::string_view nameOf(const std::array<std::pair<E, std::string_view>, N>& names, E e) {
    for (const auto& [v, n] : names)
        if (v == e)
            return n;
    return {};
}

template <typename E, std::size_t N>
std::optional<E> fromName(const std::array<std::pair<E, std::string_view>, N>& names, std::string_view s) {
    for (const auto& [v, n] : names)
        if (n == s)
            return v;
    return std::nullopt;
}

// Clamps a 64-bit sum back into int (offsets near INT_MAX).
int clampInt(long long v) { return int(std::clamp<long long>(v, INT_MIN, INT_MAX)); }

// Drops each change that writes what the cell holds, but for a continuation
// whose lead the edit changes: the settle keeps a pair written over an old
// one whole only when the edit writes both halves (PLAN §16, Editing), and
// typing a cluster over a lead or joining a mark to it leaves the
// continuation as it was. A typed edit's lead whose continuation it makes
// something else stays too: a narrow cluster typed over its own base, which
// the settle would otherwise take for a lead left as it was.
void dropNoOps(CellEdit& e) {
    std::set<std::pair<int, int>> changed;  // (y, x)
    std::set<std::pair<int, int>> unpaired; // (y, x): continuations made something else
    for (const CellChange& c : e.changes) {
        if (!identical(c.after, c.before))
            changed.insert({c.y, c.x});
        if (c.before.ch.isContinuation() && !c.after.ch.isContinuation())
            unpaired.insert({c.y, c.x});
    }
    std::erase_if(e.changes, [&](const CellChange& c) {
        if (!identical(c.after, c.before))
            return false;
        if (c.after.ch.isContinuation())
            return !changed.contains({c.y, c.x - 1});
        return !(e.typed && c.x < INT_MAX && unpaired.contains({c.y, c.x + 1}));
    });
}

// A pair the canvas edit writes, one half of which is off the layer or in
// `lost` (PLAN §16): a typed one is new and fitted whole or not at all, so
// the other half is dropped too; any other edit's (a move, a paste) is
// clipped as at the canvas edge, the half left a space in its colours. A
// pair is judged by what the edit leaves, so a continuation it writes
// beside a lead it leaves out as unchanged (a pair moved onto its own
// glyph) is a pair with the layer's cell as its lead.
void fitHalfPairs(const Layer& layer, const CellEdit& canvasEdit,
                  const std::set<std::pair<long long, long long>>& lost, CellEdit& e) {
    // what the edit leaves, the layer's cell where it leaves one out
    const EditedCells written(canvasEdit, [&layer](int x, int y) { return layer.cellAt(x, y); });
    std::set<std::pair<int, int>> cells;  // (y, x): the cells the edit writes
    for (const CellChange& c : canvasEdit.changes)
        cells.insert({c.y, c.x});
    const auto gone = [&](long long lx, long long ly) {
        return lx < 0 || ly < 0 || lx >= layer.width() || ly >= layer.height() || lost.contains({ly, lx});
    };
    std::set<std::pair<long long, long long>> drop;
    std::map<std::pair<long long, long long>, Cell> spaced;  // (y, x) on the layer
    for (const auto& [y, x] : cells) {
        const Cell& after = *written.at(x, y);
        if (!after.ch.isContinuation() || x == INT_MIN)
            continue;
        // off the layer, a lead left out is unknown; only the continuation
        // can be kept then, so its own colours are all the space needs
        const Cell* lead = written.at(x - 1, y);
        if (lead && lead->ch.isContinuation())
            continue;
        const long long lx = 1LL * x - layer.props.x, ly = 1LL * y - layer.props.y;
        if (gone(lx - 1, ly) == gone(lx, ly))
            continue;
        if (e.typed) {
            drop.insert({ly, lx - 1});
            drop.insert({ly, lx});
        } else {
            const bool leadKept = !gone(lx - 1, ly);
            Cell half = leadKept ? *lead : after;
            half.ch = U' ';
            spaced[{ly, leadKept ? lx - 1 : lx}] = half;
        }
    }
    if (!drop.empty())
        std::erase_if(e.changes, [&](const CellChange& c) { return drop.contains({c.y, c.x}); });
    if (spaced.empty())
        return;
    for (CellChange& c : e.changes)
        if (const auto it = spaced.find({c.y, c.x}); it != spaced.end()) {
            c.after = it->second;
            spaced.erase(it);
        }
    // a half the edit wrote as the layer had it, a no-op until now
    for (const auto& [yx, half] : spaced)
        e.changes.push_back({int(yx.second), int(yx.first), layer.cells.at(int(yx.second), int(yx.first)), half});
    dropNoOps(e);
}

} // namespace

std::string_view layerKindName(LayerKind kind) { return nameOf(kKindNames, kind); }
std::optional<LayerKind> layerKindFromName(std::string_view name) { return fromName(kKindNames, name); }
std::string_view layerModeName(LayerMode mode) { return nameOf(kModeNames, mode); }
std::optional<LayerMode> layerModeFromName(std::string_view name) { return fromName(kModeNames, name); }

CellRect intersect(CellRect a, CellRect b) {
    if (a.empty() || b.empty())
        return {};
    const long long x0 = std::max<long long>(a.x, b.x), y0 = std::max<long long>(a.y, b.y);
    const long long x1 = std::min<long long>(1LL * a.x + a.width, 1LL * b.x + b.width);
    const long long y1 = std::min<long long>(1LL * a.y + a.height, 1LL * b.y + b.height);
    if (x1 <= x0 || y1 <= y0)
        return {};
    return {int(x0), int(y0), clampInt(x1 - x0), clampInt(y1 - y0)};
}

CellRect unite(CellRect a, CellRect b) {
    if (a.empty())
        return b.empty() ? CellRect{} : b;
    if (b.empty())
        return a;
    const long long x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
    const long long x1 = std::max<long long>(1LL * a.x + a.width, 1LL * b.x + b.width);
    const long long y1 = std::max<long long>(1LL * a.y + a.height, 1LL * b.y + b.height);
    return {int(x0), int(y0), clampInt(x1 - x0), clampInt(y1 - y0)};
}

CellRect unite(CellRect a, CellRect b, CellRect clip) { return unite(intersect(a, clip), intersect(b, clip)); }

const Cell* Layer::cellAt(int cx, int cy) const {
    const long long lx = 1LL * cx - props.x, ly = 1LL * cy - props.y;
    if (lx < 0 || ly < 0 || lx >= width() || ly >= height())
        return nullptr;
    return &cells.at(int(lx), int(ly));
}

Cell transparentCell() {
    Cell c;
    c.transparent = true;
    return c;
}

std::string trimmedLayerName(const std::string& name) { return QString::fromStdString(name).trimmed().toStdString(); }

Layer makeLayer(LayerKind kind, int width, int height, std::string name, int x, int y) {
    Layer l;
    l.props.kind = kind;
    l.props.name = std::move(name);
    l.props.x = x;
    l.props.y = y;
    l.cells = Canvas(width, height);
    const Cell t = transparentCell();
    for (int cy = 0; cy < l.cells.height(); ++cy)
        for (int cx = 0; cx < l.cells.width(); ++cx)
            l.cells.at(cx, cy) = t;
    return l;
}

Layer bake(Layer layer, bool ice) {
    if (styledAtComposite(layer.props)) {
        layer.cells = styledCells(layer, ice);
        // a styled pixel layer composites in the normal mode whatever its own
        if (layer.props.kind == LayerKind::Pixels)
            layer.props.mode = LayerMode::Normal;
        layer.props.kind = LayerKind::Cells;
        layer.props.style.reset();
    } else if (layer.props.kind == LayerKind::Text || layer.props.kind == LayerKind::Generator) {
        layer.props.kind = LayerKind::Cells;
        layer.props.text.reset();
        layer.props.style.reset();
    } else {
        // a style with nothing switched on draws nothing
        layer.props.style.reset();
    }
    return layer;
}

StrokeOptions layerStrokeOptions(const Layer& layer, StrokeOptions base) {
    base.lockTransparent = layer.props.alphaLocked;
    base.pixelLayer = layer.props.kind == LayerKind::Pixels;
    return base;
}

bool layerPaintable(const Layer& layer, int cx, int cy) {
    const Cell* c = layer.cellAt(cx, cy);
    if (!c || layer.props.locked || layer.props.text)
        return false;
    if (!layer.props.alphaLocked)
        return true;
    if (layer.props.kind == LayerKind::Pixels) {
        const LayerPixels p = layerPixels(*c);
        return p.top || p.bottom;
    }
    return !c->transparent;
}

bool layerPixelPaintable(const Layer& layer, int cx, int py) {
    // an arithmetic shift (C++20): a negative row floors
    const Cell* c = layer.cellAt(cx, py >> 1);
    if (!c || layer.props.locked)
        return false;
    if (!layer.props.alphaLocked)
        return true;
    const LayerPixels p = layerPixels(*c);
    return bool((py & 1) ? p.bottom : p.top);
}

LayerColours layerColours(const Cell& cell) {
    if (cell.transparent) {
        switch (cell.ch.codePointOr(kNoCodePoint)) {
        case kUpperHalf: return {cell.fg, std::nullopt};
        case kLowerHalf: return {std::nullopt, cell.fg};
        default: return {};
        }
    }
    if (const auto pair = halfColours(cell, true))
        return {pair->top, pair->bottom};
    return {cell.bg, cell.bg};
}

LayerPixels layerPixels(const Cell& cell) {
    const LayerColours p = layerColours(cell);
    const auto index = [](const std::optional<Color>& c) {
        return c ? std::optional<std::uint8_t>(c->paletteIndex()) : std::nullopt;
    };
    return {index(p.top), index(p.bottom)};
}

Cell pixelLayerCell(LayerColours p) {
    if (p.top && p.bottom)
        return halfBlockCell(HalfColours{*p.top, *p.bottom}, true);
    Cell c = transparentCell();
    if (p.top || p.bottom) {
        c.ch = p.top ? kUpperHalf : kLowerHalf;
        c.fg = p.top ? *p.top : *p.bottom;
    }
    return c;
}

namespace {

std::optional<Color> indexedOrNone(std::optional<std::uint8_t> i) {
    return i ? std::optional<Color>(Color::indexed(*i)) : std::nullopt;
}

} // namespace

Cell pixelLayerCell(LayerPixels p) { return pixelLayerCell(LayerColours{indexedOrNone(p.top), indexedOrNone(p.bottom)}); }

Cell setLayerPixel(const Cell& cell, bool bottom, std::optional<Color> colour) {
    LayerColours p = layerColours(cell);
    (bottom ? p.bottom : p.top) = colour;
    return pixelLayerCell(p);
}

Cell setLayerPixel(const Cell& cell, bool bottom, std::optional<std::uint8_t> colour) {
    return setLayerPixel(cell, bottom, indexedOrNone(colour));
}

Cell setLayerPixel(const Cell& cell, bool bottom, std::nullopt_t) {
    return setLayerPixel(cell, bottom, std::optional<Color>());
}

Cell halfPixelOver(const Cell& half, const Cell& under, bool pixelLayer, bool ice) {
    const LayerColours p = layerColours(half);
    Cell out = under;
    // as PixelPainter::painted plots a pixel
    const bool layerCell = pixelLayer || under.transparent;
    if (p.top)
        out = layerCell ? setLayerPixel(out, false, p.top) : setHalfBlock(out, false, *p.top, ice);
    if (p.bottom)
        out = layerCell ? setLayerPixel(out, true, p.bottom) : setHalfBlock(out, true, *p.bottom, ice);
    return out;
}

Cell pixelCellOnCells(const Cell& cell, bool ice) {
    if (const auto pair = halfColours(cell, true))
        return halfBlockCell(*pair, ice);
    Cell c = cell;
    if (!ice && brightColour(c.bg))
        c.bg = darkColour(c.bg);
    return c;
}

CellEdit toLayerEdit(const Layer& layer, const CellEdit& canvasEdit) {
    CellEdit out;
    // a cell named twice keeps its first place and takes its last change
    std::unordered_map<long long, std::size_t> seen;
    for (const CellChange& c : canvasEdit.changes) {
        const long long lx = 1LL * c.x - layer.props.x, ly = 1LL * c.y - layer.props.y;
        if (lx < 0 || ly < 0 || lx >= layer.width() || ly >= layer.height())
            continue;
        const auto [it, added] = seen.try_emplace(ly * layer.width() + lx, out.changes.size());
        if (added)
            // the layer's own cell, not what the tool saw there (the composite)
            out.changes.push_back({int(lx), int(ly), layer.cells.at(int(lx), int(ly)), c.after});
        else
            out.changes[it->second].after = c.after;
    }
    out.moves = canvasEdit.moves;
    out.dithers = canvasEdit.dithers;
    out.typed = canvasEdit.typed;
    dropNoOps(out);
    return out;
}

std::optional<CellEdit> fitLayerEdit(const Layer& layer, const CellEdit& canvasEdit,
                                     const std::function<Cell(int, int)>& below, bool ice) {
    CellEdit e = toLayerEdit(layer, canvasEdit);
    std::set<std::pair<long long, long long>> lost;  // (y, x) on the layer: changes alpha lock refuses
    const bool pixels = layer.props.kind == LayerKind::Pixels;
    for (CellChange& c : e.changes) {
        if (pixels) {
            if (!c.after.transparent && !halfBlocks(c.after, true))
                return std::nullopt;
            c.after = pixelLayerCell(layerColours(c.after));
        } else if (c.after.transparent) {
            const LayerPixels half = layerPixels(c.after);
            if (half.top || half.bottom) {
                // a half pixel (pasted from a pixel layer) over what the
                // layers below show, as its clear half showed them
                const Cell under = below ? below(c.x + layer.props.x, c.y + layer.props.y) : Cell{};
                c.after = halfPixelOver(c.after, under, false, ice);
            } else {
                c.after = transparentCell();
            }
        }
    }
    dropNoOps(e);
    if (layer.props.alphaLocked) {
        // what is opaque is frozen both ways: a cell (a pixel, on a pixel
        // layer) is neither cleared nor painted where it was clear
        const auto clears = [pixels](const CellChange& c) {
            if (!pixels)
                return c.after.transparent && !c.before.transparent;
            const LayerPixels a = layerPixels(c.after), b = layerPixels(c.before);
            return (b.top && !a.top) || (b.bottom && !a.bottom);
        };
        const auto frozen = [pixels](const CellChange& c) {
            if (!pixels)
                return c.after.transparent != c.before.transparent;
            const LayerPixels a = layerPixels(c.after), b = layerPixels(c.before);
            return a.top.has_value() != b.top.has_value() || a.bottom.has_value() != b.bottom.has_value();
        };
        // a move keeps what it lifts only by copying it: refused whole
        if (e.moves && std::any_of(e.changes.begin(), e.changes.end(), clears))
            return std::nullopt;
        std::erase_if(e.changes, [&](const CellChange& c) {
            if (!frozen(c))
                return false;
            lost.insert({c.y, c.x});
            return true;
        });
    }
    fitHalfPairs(layer, canvasEdit, lost, e);
    return e;
}

Canvas layerCanvas(const Layer& layer, int width, int height) {
    Canvas out(width, height);
    const Cell t = transparentCell();
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const Cell* c = layer.cellAt(x, y);
            out.at(x, y) = c ? *c : t;
        }
    return out;
}

CellEdit toCanvasEdit(const Layer& layer, const CellEdit& layerEdit) {
    CellEdit out;
    for (const CellChange& c : layerEdit.changes) {
        const long long cx = 1LL * c.x + layer.props.x, cy = 1LL * c.y + layer.props.y;
        if (cx < INT_MIN || cx > INT_MAX || cy < INT_MIN || cy > INT_MAX)
            continue;
        out.changes.push_back({int(cx), int(cy), c.before, c.after});
    }
    out.moves = layerEdit.moves;
    return out;
}

CellRect dirtyRect(const Layer& layer, const CellEdit& layerEdit) {
    CellRect r;
    for (const CellChange& c : toCanvasEdit(layer, layerEdit).changes)
        r = unite(r, CellRect{c.x, c.y, 1, 1});
    if (!r.empty() && styledAtComposite(layer.props))
        r = unite(r, layer.bounds());
    return r;
}

LayerStack::LayerStack(int width, int height) : w_(std::max(0, width)), h_(std::max(0, height)) {}

LayerStack LayerStack::fromCanvas(const Canvas& canvas, std::string name) {
    LayerStack s(canvas.width(), canvas.height());
    Layer l;
    l.props.name = std::move(name);
    l.cells = canvas;
    for (int y = 0; y < l.cells.height(); ++y)
        for (int x = 0; x < l.cells.width(); ++x)
            l.cells.at(x, y).transparent = false;
    s.add(std::move(l));
    return s;
}

void LayerStack::resize(int width, int height) {
    w_ = std::max(0, width);
    h_ = std::max(0, height);
}

LayerId LayerStack::add(Layer layer, std::optional<std::size_t> index) {
    if (layer.props.id == 0) {
        if (next_ == 0)
            throw LayerError("layer ids exhausted");
        layer.props.id = next_;
        if (find(next_))  // can't happen: next_ is above every id held
            throw LayerError("layer id " + std::to_string(next_) + " is already in the stack");
    } else if (find(layer.props.id)) {
        throw LayerError("layer id " + std::to_string(layer.props.id) + " is already in the stack");
    }
    const LayerId id = layer.props.id;
    // ids given later stay above every id held; once the last id is taken
    // next_ is 0 for good (id + 1 wraps to it), so nothing is given again
    if (next_ != 0 && id >= next_)
        next_ = id + 1;
    const std::size_t at = std::min(index.value_or(layers_.size()), layers_.size());
    layers_.insert(layers_.begin() + std::ptrdiff_t(at), std::move(layer));
    return id;
}

void LayerStack::reserveIds(LayerId next) {
    if (next_ != 0 && (next == 0 || next > next_))
        next_ = next;
}

std::optional<Layer> LayerStack::remove(LayerId id) {
    const auto i = indexOf(id);
    if (!i)
        return std::nullopt;
    Layer l = std::move(layers_[*i]);
    layers_.erase(layers_.begin() + std::ptrdiff_t(*i));
    return l;
}

bool LayerStack::move(LayerId id, std::size_t index) {
    const auto i = indexOf(id);
    if (!i)
        return false;
    const std::size_t to = std::min(index, layers_.size() - 1);
    if (to == *i)
        return true;
    Layer l = std::move(layers_[*i]);
    layers_.erase(layers_.begin() + std::ptrdiff_t(*i));
    layers_.insert(layers_.begin() + std::ptrdiff_t(to), std::move(l));
    return true;
}

Layer* LayerStack::find(LayerId id) {
    const auto i = indexOf(id);
    return i ? &layers_[*i] : nullptr;
}

const Layer* LayerStack::find(LayerId id) const {
    const auto i = indexOf(id);
    return i ? &layers_[*i] : nullptr;
}

std::optional<std::size_t> LayerStack::indexOf(LayerId id) const {
    if (id == 0)
        return std::nullopt;
    for (std::size_t i = 0; i < layers_.size(); ++i)
        if (layers_[i].props.id == id)
            return i;
    return std::nullopt;
}

} // namespace bw

namespace bw {

// ---- reference layers --------------------------------------------------------

bool ReferenceImage::operator==(const ReferenceImage& o) const {
    const bool sameBytes = bytes == o.bytes || (bytes && o.bytes && *bytes == *o.bytes);
    return sameBytes && x == o.x && y == o.y && width == o.width && height == o.height && opacity == o.opacity;
}

std::optional<std::string_view> referenceImageType(std::string_view bytes) {
    if (bytes.starts_with(std::string_view("\x89PNG\r\n\x1a\n", 8)))
        return "png";
    if (bytes.starts_with(std::string_view("\xff\xd8\xff", 3)))
        return "jpg";
    return {};
}

} // namespace bw
