#include "blockwright/merge.h"

#include "blockwright/project.h"
#include "blockwright/style_draw.h"

#include <algorithm>
#include <cstdint>

namespace bw {

namespace {

// The properties `bake` gives the layer, without drawing its cells.
LayerProperties bakedProps(const LayerProperties& p) {
    LayerProperties b = p;
    if (p.kind == LayerKind::Text || p.kind == LayerKind::Generator) {
        b.kind = LayerKind::Cells;
    } else if (styledAtComposite(p)) {
        if (p.kind == LayerKind::Pixels)
            b.mode = LayerMode::Normal;
        b.kind = LayerKind::Cells;
    }
    return b;
}

// Whether laying the cell writes anything: an opaque cell, or a pixel
// layer's cell holding a pixel.
bool writes(LayerKind kind, const Cell& c) {
    if (kind == LayerKind::Pixels) {
        const LayerPixels p = layerPixels(c);
        return p.top || p.bottom;
    }
    return !c.transparent;
}

// Both layers' bounds, in 64 bits: unite() saturates.
struct Bounds {
    std::int64_t x = 0, y = 0, w = 0, h = 0;
};

// The canvas rectangle holding every cell of `layer` that writes something
// (writes); empty when none does.
CellRect writtenBounds(const Layer& layer) {
    int x0 = layer.width(), y0 = layer.height(), x1 = -1, y1 = -1;
    for (int y = 0; y < layer.height(); ++y)
        for (int x = 0; x < layer.width(); ++x)
            if (writes(layer.props.kind, layer.cells.at(x, y))) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y);
            }
    if (x1 < 0)
        return {};
    return {layer.props.x + x0, layer.props.y + y0, x1 - x0 + 1, y1 - y0 + 1};
}

// The lower layer's bounds and the cells the baked upper layer writes: a
// cell the upper leaves transparent outside the lower layer adds nothing,
// and a live text layer can be as wide as its wrap width.
Bounds bothBounds(const Layer& lower, const Layer& bakedUpper) {
    const CellRect ra = lower.bounds(), rb = writtenBounds(bakedUpper);
    if (ra.empty())
        return {rb.x, rb.y, rb.width, rb.height};
    if (rb.empty())
        return {ra.x, ra.y, ra.width, ra.height};
    const std::int64_t x0 = std::min<std::int64_t>(ra.x, rb.x), y0 = std::min<std::int64_t>(ra.y, rb.y);
    const std::int64_t x1 = std::max<std::int64_t>(std::int64_t(ra.x) + ra.width, std::int64_t(rb.x) + rb.width);
    const std::int64_t y1 = std::max<std::int64_t>(std::int64_t(ra.y) + ra.height, std::int64_t(rb.y) + rb.height);
    return {x0, y0, x1 - x0, y1 - y0};
}

} // namespace

std::optional<MergeProblem> mergeProblem(const Layer& lower, const Layer& upper, bool cells, bool ice) {
    const LayerProperties& lp = lower.props;
    if (!lp.visible || !upper.props.visible)
        return MergeProblem::Hidden;
    if (lp.locked || upper.props.locked)
        return MergeProblem::Locked;
    if (lp.kind != LayerKind::Cells || styledAtComposite(lp))
        return MergeProblem::LowerKind;
    if (upper.props.kind == LayerKind::Reference)
        return MergeProblem::UpperKind;
    const LayerProperties up = bakedProps(upper.props);
    const bool replaces = up.kind != LayerKind::Pixels && up.mode == LayerMode::Normal;
    // a chars-only or colours-only lower layer stays one: the upper must lay
    // the same part of a cell it does
    if (lp.mode != LayerMode::Normal && (up.kind == LayerKind::Pixels || up.mode != lp.mode))
        return MergeProblem::Mode;
    if (!cells)
        return std::nullopt;
    const Layer baked = bake(upper, ice);
    const Bounds b = bothBounds(lower, baked);
    if (b.w > 65535 || b.h > 65535 || std::uint64_t(b.w * b.h) > project::kMaxLayerCells)
        return MergeProblem::TooLarge;
    if (lp.mode == LayerMode::Normal && !replaces) {
        // what such a layer shows over a cell the lower leaves transparent
        // comes from the layers under both
        for (int y = 0; y < baked.height(); ++y)
            for (int x = 0; x < baked.width(); ++x) {
                if (!writes(up.kind, baked.cells.at(x, y)))
                    continue;
                const Cell* under = lower.cellAt(baked.props.x + x, baked.props.y + y);
                if (!under || under->transparent)
                    return MergeProblem::Uncovered;
            }
    }
    return std::nullopt;
}

CellRect mergedBounds(const Layer& lower, const Layer& upper, bool ice) {
    const Bounds b = bothBounds(lower, bake(upper, ice));
    return {int(b.x), int(b.y), int(b.w), int(b.h)};
}

Layer mergeLayers(const Layer& lower, const Layer& upper, bool ice) {
    Layer up = bake(upper, ice);
    const Bounds b = bothBounds(lower, up);
    Layer merged = lower;
    if (b.w <= 0 || b.h <= 0)
        return merged;
    const int ox = int(b.x), oy = int(b.y), w = int(b.w), h = int(b.h);
    // the two alone on a canvas their bounds' size, over nothing
    LayerStack two(w, h);
    Layer lo = lower;
    lo.props.id = 0;
    lo.props.x -= ox;
    lo.props.y -= oy;
    up.props.id = 0;
    up.props.x -= ox;
    up.props.y -= oy;
    const LayerKind upKind = up.props.kind;
    two.add(lo);
    two.add(up);
    CompositeOptions options;
    options.ice = ice;
    options.ground = transparentCell();
    const Canvas shown = composite(two, options);

    merged.props.x = ox;
    merged.props.y = oy;
    merged.cells = Canvas(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Cell* l = lo.cellAt(x, y);
            const Cell* u = up.cellAt(x, y);
            const bool written = (l && !l->transparent) || (u && writes(upKind, *u));
            merged.cells.at(x, y) = written ? shown.at(x, y) : l ? *l : transparentCell();
        }
    return merged;
}

bool mergeKeepsPicture(const LayerStack& stack, std::size_t upper, const Layer& merged,
                       const CompositeOptions& options) {
    const Layer& up = stack[upper];
    const Layer& lo = stack[upper - 1];
    const CellRect canvas = stack.canvasRect();
    CellRect r = intersect(unite(unite(lo.bounds(), up.bounds()), merged.bounds()), canvas);
    if (r.empty())
        return true;
    r = intersect(CellRect{r.x - 1, r.y, r.width + 2, r.height}, canvas);
    LayerStack after = stack;
    after.remove(up.props.id);
    Layer* into = after.find(lo.props.id);
    *into = merged;
    into->props.id = lo.props.id;
    return compositeRect(stack, r, options) == compositeRect(after, r, options);
}

} // namespace bw
