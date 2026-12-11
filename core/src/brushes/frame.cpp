#include "blockwright/brushes/frame.h"

#include "blockwright/brushes/drawing.h"
#include "blockwright/layer.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace bw {

namespace {

// Writes the frame cell it is handed before each dab, as each symmetry image
// writes it (dabGlyph), as the glyph brush does.
class FrameBrush : public Brush {
public:
    explicit FrameBrush(const std::function<Cell(int, int)>& below) : below_(below) {}

    std::string_view name() const override { return "frame"; }
    std::optional<Cell> paintCell(const Stroke& stroke, int x, int y, double) const override {
        Cell c = cell;
        std::optional<char32_t> cp = c.ch.codePoint();
        if (cp) {
            cp = dabGlyph(*cp, stroke.currentDab());
            c.ch = *cp;
        }
        const std::optional<Cell> was = stroke.originalAt(x, y);
        if (!keepBg || !was)
            return c;
        if (stroke.options().pixelLayer) {
            LayerPixels p = layerPixels(*was);
            const std::uint8_t f = c.fg.paletteIndex();
            if (cp == U'█')
                p = {f, f};
            else if (cp == U'▀')
                p.top = f;
            else if (cp == U'▄')
                p.bottom = f;
            return pixelLayerCell(p);
        }
        if (!was->transparent)
            c.bg = was->bg;
        else if (below_)
            c.bg = below_(x, y).bg;
        return c;
    }
    Cell cell;
    bool keepBg = false;

private:
    const std::function<Cell(int, int)>& below_;
};

// One axis of frameRect: the span from `from` to `to`, at least `minimum`
// long, grown on the side `to` lies.
std::pair<int, int> span(int from, int to, int minimum) {
    int lo = std::min(from, to), hi = std::max(from, to);
    if (hi - lo + 1 < minimum) {
        if (to < from)
            lo = hi - minimum + 1;
        else
            hi = lo + minimum - 1;
    }
    return {lo, hi};
}

} // namespace

std::optional<std::pair<char32_t, std::vector<char32_t>>> frameUnheldGlyph(const FrameStyle& style,
                                                                          const Symmetry& symmetry, int width,
                                                                          int height) {
    const Canvas& src = style.source;
    for (int y = 0; y < src.height(); ++y)
        for (int x = 0; x < src.width(); ++x) {
            const Cell& cell = src.at(x, y);
            const std::optional<char32_t> cp = cell.ch.codePoint();
            const bool middle = x >= style.left && x < src.width() - style.right && y >= style.top &&
                                y < src.height() - style.bottom;
            if (cell.transparent || !cp || (middle && !style.fill))
                continue;
            std::vector<char32_t> unheld = pixelsUnheldGlyphs(*cp, symmetry, width, height);
            if (!unheld.empty())
                return std::pair{*cp, std::move(unheld)};
        }
    return std::nullopt;
}

CellRect frameRect(const FrameStyle& style, int fromX, int fromY, int toX, int toY) {
    const auto [x0, x1] = span(fromX, toX, style.minimumWidth());
    const auto [y0, y1] = span(fromY, toY, style.minimumHeight());
    return CellRect{x0, y0, x1 - x0 + 1, y1 - y0 + 1};
}

CellEdit frameEdit(const Canvas& canvas, const StrokeOptions& options, const FrameStyle& style, bool penColours,
                   const Pen& pen, int fromX, int fromY, int toX, int toY, bool erase, const Cell& blank,
                   const std::function<Cell(int, int)>& below) {
    const CellRect r = frameRect(style, fromX, fromY, toX, toY);
    std::vector<bool> keep;
    std::optional<Canvas> frame = drawFrame(style, r.width, r.height, &keep);
    if (!frame)
        return {};
    if (penColours)
        frame = recolourFrame(std::move(*frame), pen.fg, pen.bg);
    FrameBrush brush(below);
    Stroke stroke(canvas, brush, BrushSettings{}, options);
    for (int y = 0; y < frame->height(); ++y)
        for (int x = 0; x < frame->width(); ++x) {
            const Cell& c = frame->at(x, y);
            if (c.transparent)
                continue;
            brush.cell = erase ? blank : c;
            brush.keepBg = !erase && keep[std::size_t(y) * std::size_t(frame->width()) + std::size_t(x)];
            stroke.addDab(Dab{r.x + x, r.y + y}, false);
        }
    return stroke.edit();
}

} // namespace bw
