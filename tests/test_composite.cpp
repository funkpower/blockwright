// The compositor (PLAN §5): the compositing rules, their properties, the
// dirty-rect recomposite, Phase 3's done-when (shade under a pixel layer
// composites with no specks) and timings.

#include "blockwright/composite.h"
#include "portable_random.h"
#include "blockwright/ansi.h"
#include "blockwright/brushes/shading.h"
#include "blockwright/lint.h"
#include "blockwright/ramp.h"
#include "blockwright/shapes.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <climits>
#include <cstdio>
#include <random>
#include <set>

using namespace bw;

namespace {

Cell cell(char32_t ch, std::uint8_t fg, std::uint8_t bg, std::uint8_t attrs = 0) {
    return Cell{ch, Color::indexed(fg), Color::indexed(bg), attrs, false};
}

Layer filledLayer(LayerKind kind, int w, int h, const Cell& c, int x = 0, int y = 0) {
    Layer l = makeLayer(kind, w, h, {}, x, y);
    for (int cy = 0; cy < h; ++cy)
        for (int cx = 0; cx < w; ++cx)
            l.cells.at(cx, cy) = c;
    return l;
}

Layer pixelLayer(int w, int h, int x = 0, int y = 0) { return makeLayer(LayerKind::Pixels, w, h, {}, x, y); }

void setPixel(Layer& l, int x, int py, std::optional<std::uint8_t> colour) {
    Cell& c = l.cells.at(x, py >> 1);
    c = setLayerPixel(c, (py & 1) != 0, colour);
}

LayerStack stackOf(int w, int h, std::vector<Layer> layers) {
    LayerStack s(w, h);
    for (Layer& l : layers)
        s.add(std::move(l));
    return s;
}

struct Rng {
    std::mt19937 g;
    explicit Rng(unsigned seed) : g(seed) {}
    int range(int lo, int hi) { return bwtest::uniformInt(g, lo, hi); }
    bool chance(int percent) { return range(0, 99) < percent; }
};

Color randomColour(Rng& r) {
    if (r.chance(10))
        return Color::fromRgb(Rgb{std::uint8_t(r.range(0, 255)), std::uint8_t(r.range(0, 255)),
                                  std::uint8_t(r.range(0, 255))});
    return Color::indexed(std::uint8_t(r.range(0, 15)));
}

Cell randomOpaqueCell(Rng& r) {
    static const char32_t glyphs[] = {U' ', U'█', U'▀', U'▄', U'░', U'▒', U'▓', U'A', U'z', U'▌', U'·', U'\0'};
    Cell c;
    c.ch = glyphs[r.range(0, int(std::size(glyphs)) - 1)];
    c.fg = randomColour(r);
    c.bg = randomColour(r);
    c.attrs = r.chance(10) ? attr::Blink : 0;
    return c;
}

Cell randomCell(Rng& r, LayerKind kind) {
    if (kind == LayerKind::Pixels) {
        LayerPixels p;
        if (r.chance(60))
            p.top = std::uint8_t(r.range(0, 15));
        if (r.chance(60))
            p.bottom = std::uint8_t(r.range(0, 15));
        return pixelLayerCell(p);
    }
    if (r.chance(40))
        return transparentCell();
    return randomOpaqueCell(r);
}

Layer randomLayer(Rng& r, int cw, int ch) {
    static const LayerKind kinds[] = {LayerKind::Cells, LayerKind::Pixels, LayerKind::Text, LayerKind::Cells,
                                      LayerKind::Pixels, LayerKind::Text, LayerKind::Generator,
                                      LayerKind::Reference};
    const LayerKind kind = kinds[r.range(0, int(std::size(kinds)) - 1)];
    const int w = r.range(1, cw + 6), h = r.range(1, ch + 4);
    Layer l = makeLayer(kind, w, h, {}, r.range(-w, cw), r.range(-h, ch));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            l.cells.at(x, y) = randomCell(r, kind);
    l.props.visible = r.chance(85);
    l.props.locked = r.chance(20);
    l.props.alphaLocked = r.chance(20);
    l.props.mode = static_cast<LayerMode>(r.range(0, 2));
    return l;
}

LayerStack randomStack(Rng& r, int w, int h, int maxLayers = 6) {
    LayerStack s(w, h);
    const int n = r.range(1, maxLayers);
    for (int i = 0; i < n; ++i)
        s.add(randomLayer(r, w, h));
    return s;
}

} // namespace

TEST_CASE("transparent cells show what's below", "[layers][composite]") {
    const Cell a = cell(U'a', Red, Blue);
    Layer top = makeLayer(LayerKind::Cells, 4, 3);
    top.cells.at(2, 1) = cell(U'b', White, Black);
    const Canvas c = composite(stackOf(4, 3, {filledLayer(LayerKind::Cells, 4, 3, a), top}));
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 4; ++x)
            CHECK(c.at(x, y) == (x == 2 && y == 1 ? cell(U'b', White, Black) : a));
    // a transparent pixel half shows the half below
    Layer px = pixelLayer(4, 3);
    setPixel(px, 0, 0, Yellow);
    const Canvas p = composite(stackOf(4, 3, {filledLayer(LayerKind::Cells, 4, 3, cell(U'▀', Green, Blue)), px}));
    CHECK(halfBlocks(p.at(0, 0)) == HalfPair{Yellow, Blue});
    CHECK(p.at(1, 0) == cell(U'▀', Green, Blue));
}

TEST_CASE("a pixel half over a pixel cell keeps its colour and the half under", "[layers][composite][ice]") {
    // every pixel cell, blinking or not, both iCE settings, every colour in
    // either half: the pixel shows its colour, the other half the colour
    // under it (its dark counterpart with iCE off where two bright colours
    // would share the cell), and the cell blinks only where the half under
    // was blinking (the foreground, a different colour from the background)
    // and the pixel's colour can be the background (dark, with iCE off):
    // then the half under stays the foreground. Without those two cases it
    // is what the half-block tools paint.
    int same = 0;
    for (bool ice : {true, false})
        for (char32_t ch : {U' ', kFullBlock, kUpperHalf, kLowerHalf})
            for (int fg = 0; fg < 16; ++fg)
                for (int bg = 0; bg < 16; ++bg)
                    for (std::uint8_t a : {std::uint8_t(0), attr::Blink}) {
                        const Cell below = cell(ch, std::uint8_t(fg), std::uint8_t(bg), a);
                        const LayerStack base = stackOf(1, 1, {filledLayer(LayerKind::Cells, 1, 1, below)});
                        for (int py : {0, 1})
                            for (int colour = 0; colour < 16; ++colour) {
                                LayerStack s = base;
                                Layer px = pixelLayer(1, 1);
                                setPixel(px, 0, py, std::uint8_t(colour));
                                s.add(px);
                                CompositeOptions o;
                                o.ice = ice;
                                const Cell got = composite(s, o).at(0, 0);
                                const HalfPair under = *halfBlocks(below, ice);
                                std::uint8_t other = py ? under.top : under.bottom;
                                const Cell shownBelow = iceCell(below, ice);
                                const std::uint8_t fgBelow = shownBelow.fg.paletteIndex();
                                const bool blinkingHalf = (shownBelow.attrs & attr::Blink) && other == fgBelow &&
                                                          fgBelow != shownBelow.bg.paletteIndex();
                                const bool clash = !ice && colour >= 8 && other >= 8 && other != colour;
                                if (clash)
                                    other &= 7;
                                const HalfPair want = py ? HalfPair{other, std::uint8_t(colour)}
                                                         : HalfPair{std::uint8_t(colour), other};
                                const bool blinkUnder = iceCell(below, ice).attrs & attr::Blink;
                                const bool keepsBlink = blinkingHalf && !clash && colour != other && colour < 8;
                                const std::uint8_t wantAttrs = keepsBlink ? attr::Blink : 0;
                                const bool fgUnder = got.ch == (py ? kUpperHalf : kLowerHalf);
                                if (!clash && !blinkUnder) {
                                    const Cell tool = setHalfBlock(below, py == 1, Color::indexed(std::uint8_t(colour)), ice);
                                    CHECK(halfBlocks(tool, ice) == want);
                                    ++same;
                                }
                                if (halfBlocks(got, ice) != want || iceCell(got, ice).attrs != wantAttrs ||
                                    (keepsBlink && !fgUnder)) {
                                    INFO("ice " << ice << " ch " << int(ch) << " fg " << fg << " bg " << bg
                                                << " blink " << int(a) << " py " << py << " colour " << colour);
                                    FAIL();
                                }
                            }
                    }
    CHECK(same > 10000);
}

TEST_CASE("with iCE off a bright pixel over a shade keeps its colour", "[layers][composite][ice]") {
    // the shade's other colour shows dark with iCE off, so it takes the
    // free half instead of darkening the pixel
    const auto over = [](const Cell& below, int py, std::uint8_t colour) {
        Layer px = pixelLayer(1, 1);
        setPixel(px, 0, py, colour);
        CompositeOptions o;
        o.ice = false;
        return composite(stackOf(1, 1, {filledLayer(LayerKind::Cells, 1, 1, below), px}), o).at(0, 0);
    };
    CHECK(halfBlocks(over(cell(kShadeDark, DarkGrey, Black), 0, Yellow), false) == HalfPair{Yellow, Black});
    CHECK(halfBlocks(over(cell(kShadeMedium, DarkGrey, Black), 0, LightRed), false) == HalfPair{LightRed, Black});
    // no clash: the shade's main colour as with iCE on
    CHECK(halfBlocks(over(cell(kShadeDark, DarkGrey, Black), 0, Red), false) == HalfPair{Red, DarkGrey});
    CHECK(halfBlocks(over(cell(kShadeLight, White, Blue), 1, Yellow), false) == HalfPair{Blue, Yellow});
}

TEST_CASE("hidden layers add nothing; locked ones composite as any other", "[layers][composite]") {
    const Cell under = cell(U'.', Grey, Black), x = cell(U'x', White, Red);
    const Layer base = filledLayer(LayerKind::Cells, 2, 2, under);
    Layer l = filledLayer(LayerKind::Cells, 1, 1, x);
    const Canvas shown = composite(stackOf(2, 2, {base, l}));
    CHECK(shown.at(0, 0) == x);
    l.props.locked = true;
    l.props.alphaLocked = true;
    CHECK(composite(stackOf(2, 2, {base, l})) == shown);
    l.props.visible = false;
    CHECK(composite(stackOf(2, 2, {base, l})) == composite(stackOf(2, 2, {base})));
    // reference layers aren't composited (nor exported)
    const Layer ref = filledLayer(LayerKind::Reference, 2, 2, x);
    CHECK(flatten(stackOf(2, 2, {base, ref})) == composite(stackOf(2, 2, {base})));
}

TEST_CASE("a dirty-rect recomposite equals a full composite on that rect", "[layers][composite][dirty]") {
    Rng r(15);
    for (int trial = 0; trial < 300; ++trial) {
        LayerStack s = randomStack(r, 24, 12);
        CompositeOptions o;
        o.ice = r.chance(50);
        Canvas shown = composite(s, o);
        // a few edits in a row, each recomposited by what it changed
        for (int step = 0; step < 4; ++step) {
            const std::size_t i = std::size_t(r.range(0, int(s.size()) - 1));
            Layer& l = s[i];
            CellRect dirty;
            switch (r.range(0, 3)) {
            case 0: {  // a cell edit in canvas cells, as a tool makes it
                CellEdit e;
                const int n = r.range(1, 8);
                for (int k = 0; k < n; ++k) {
                    const int x = r.range(-2, 25), y = r.range(-2, 13);
                    const Cell* before = l.cellAt(x, y);
                    e.changes.push_back({x, y, before ? *before : Cell{}, randomCell(r, l.props.kind)});
                }
                const CellEdit le = toLayerEdit(l, e);
                le.apply(l.cells);
                dirty = dirtyRect(l, le);
                break;
            }
            case 1: {  // a move
                const CellRect from = l.bounds();
                l.props.x += r.range(-5, 5);
                l.props.y += r.range(-5, 5);
                dirty = unite(from, l.bounds(), s.canvasRect());
                break;
            }
            case 2:  // visibility or mode
                if (r.chance(50))
                    l.props.visible = !l.props.visible;
                else
                    l.props.mode = static_cast<LayerMode>(r.range(0, 2));
                dirty = l.bounds();
                break;
            default:  // a layer moved in the stack changes only what it covers
                dirty = l.bounds();
                s.move(l.props.id, std::size_t(r.range(0, int(s.size()) - 1)));
                break;
            }
            recomposite(s, shown, dirty, o);
            REQUIRE(shown == composite(s, o));
        }
        // any rect of a canvas holding anything: that rect and a column
        // either side composited (PLAN §16), the rest left alone
        Canvas junk(24, 12);
        for (int y = 0; y < 12; ++y)
            for (int x = 0; x < 24; ++x)
                junk.at(x, y) = randomOpaqueCell(r);
        const Canvas before = junk;
        const CellRect rect{r.range(-5, 20), r.range(-5, 10), r.range(0, 30), r.range(0, 20)};
        recomposite(s, junk, rect, o);
        const Canvas full = composite(s, o);
        CellRect on = intersect(rect, s.canvasRect());
        if (!on.empty())
            on = intersect({on.x - 1, on.y, on.width + 2, on.height}, s.canvasRect());
        for (int y = 0; y < 12; ++y)
            for (int x = 0; x < 24; ++x) {
                REQUIRE(junk.at(x, y) == (on.contains(x, y) ? full.at(x, y) : before.at(x, y)));
                REQUIRE(compositeCell(s, x, y, o) == full.at(x, y));
            }
    }
    Canvas wrong(3, 3);
    CHECK_THROWS_AS(recomposite(LayerStack(4, 4), wrong, {0, 0, 1, 1}), LayerError);
}
