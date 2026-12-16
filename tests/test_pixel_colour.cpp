// A pixel layer keeps the pen's colour as it is (#750): an mIRC colour
// 16-98, a twelve-bit Micron colour or any RGB colour lands in its pixels,
// composites, saves and loads as that colour, never as the nearest of the
// 16. Fill floods by the colour shown (shownRgb), as on a cells layer.

#include "blockwright/composite.h"
#include "blockwright/halfblock.h"
#include "blockwright/layer.h"
#include "blockwright/project.h"
#include "blockwright/ramp.h"
#include "blockwright/target.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

using namespace bw;

namespace {

// The colours under test: mIRC 77 (#ffd39c), a twelve-bit Micron colour and
// a 24-bit one. None is a palette colour.
Color penColour() {
    return GENERATE(swatchColor(77), Color::fromRgb(Rgb{0x22, 0x99, 0x66}), Color::fromRgb(Rgb{0x12, 0x34, 0x57}));
}

// `edit`, as a tool makes it on the canvas, applied to `layer` as the
// document applies it (fitLayerEdit).
void applyToLayer(Layer& layer, const CellEdit& edit) {
    const auto fitted = fitLayerEdit(layer, edit, {}, true);
    REQUIRE(fitted);
    fitted->apply(layer.cells);
}

// A transparent pixel-layer cell holding only its top (or bottom) pixel.
Cell halfPixel(Color c, bool bottom) {
    Cell cell = transparentCell();
    cell.ch = bottom ? kLowerHalf : kUpperHalf;
    cell.fg = c;
    return cell;
}

// An opaque pixel-layer cell of one dark colour in both halves.
Cell darkPixels(Color c) {
    Cell cell;
    cell.bg = c;
    return cell;
}

} // namespace

TEST_CASE("the half-block tools paint an mIRC, Micron or RGB colour on a pixel layer as it is (#750)",
          "[layers][pixels][halfblock][irc][micron]") {
    const Color colour = penColour();
    REQUIRE_FALSE(colour.isIndexed());
    INFO("colour #" << std::hex << int(colour.rgb.r) << int(colour.rgb.g) << int(colour.rgb.b));
    Layer layer = makeLayer(LayerKind::Pixels, 4, 2, "pixels");
    const StrokeOptions options = layerStrokeOptions(layer);
    REQUIRE(options.pixelLayer);

    // cell 0 its top pixel, cell 1 its bottom one, cell 2 both
    applyToLayer(layer, plotPixels(layer.cells, {{0, 0}, {1, 1}, {2, 0}, {2, 1}}, colour, options));
    CHECK(layer.cells.at(0, 0) == halfPixel(colour, false));
    CHECK(layer.cells.at(1, 0) == halfPixel(colour, true));
    CHECK(halfColours(layer.cells.at(2, 0)) == HalfColours{colour, colour});
    CHECK_FALSE(layer.cells.at(2, 0).transparent);

    // the same through the stroke the half-block brush draws with
    HalfBlockStroke stroke(layer.cells, colour, options);
    stroke.addPoint(3, 2, false);
    stroke.addPoint(3, 3, true);
    applyToLayer(layer, stroke.edit());
    CHECK(halfColours(layer.cells.at(3, 1)) == HalfColours{colour, colour});

    // painting the other half of cell 0 keeps the top pixel's colour
    applyToLayer(layer, plotPixels(layer.cells, {{0, 1}}, Color::indexed(Red), options));
    CHECK(halfColours(layer.cells.at(0, 0)) == HalfColours{colour, Color::indexed(Red)});

    // the composite shows the colour, over the ground and over a cells layer
    LayerStack stack = LayerStack::fromCanvas(Canvas(4, 2));
    stack.add(layer);
    for (const bool ice : {true, false}) {
        INFO("iCE " << ice);
        const Canvas shown = composite(stack, CompositeOptions{ice, Cell{}});
        CHECK(halfColours(shown.at(0, 0), ice) == HalfColours{colour, Color::indexed(Red)});
        CHECK(halfColours(shown.at(1, 0), ice) == HalfColours{Color::indexed(Black), colour});
        CHECK(halfColours(shown.at(2, 0), ice) == HalfColours{colour, colour});
    }

    // it saves and loads as it is
    project::Project p;
    p.layers = stack;
    p.target = colour == swatchColor(77) ? Target::Irc : Target::Micron;
    const project::Project back = project::decode(project::encode(p));
    REQUIRE(back.layers.size() == 2);
    CHECK(back.layers[1].cells == layer.cells);
    CHECK(halfColours(back.layers[1].cells.at(2, 0)) == HalfColours{colour, colour});
}

TEST_CASE("a pixel layer's half pixel pasted onto a cells layer keeps its colour (#750)",
          "[layers][pixels][selection]") {
    const Color colour = penColour();
    for (const bool ice : {true, false}) {
        INFO("iCE " << ice);
        const Cell out = halfPixelOver(halfPixel(colour, false), Cell{}, false, ice);
        CHECK(halfColours(out, ice) == HalfColours{colour, Color::indexed(Black)});
        // an opaque pixel cell, as the compositor shows it
        const Cell both = pixelCellOnCells(halfBlockCell(HalfColours{colour, colour}), ice);
        CHECK(halfColours(both, ice) == HalfColours{colour, colour});
    }
}

TEST_CASE("fill on a pixel layer floods by the colour shown (#750)", "[layers][pixels][fill]") {
    // palette black, mIRC 88 (which shows #000000 too), #101010 (nearest to
    // palette black, but not black) and palette black again
    REQUIRE(shownRgb(swatchColor(88)) == shownRgb(Color::indexed(Black)));
    const Color nearBlack = Color::fromRgb(Rgb{0x10, 0x10, 0x10});
    REQUIRE(nearBlack.paletteIndex() == Black);
    Layer layer = makeLayer(LayerKind::Pixels, 4, 1, "pixels");
    layer.cells.at(0, 0) = darkPixels(Color::indexed(Black));
    layer.cells.at(1, 0) = darkPixels(swatchColor(88));
    layer.cells.at(2, 0) = darkPixels(nearBlack);
    layer.cells.at(3, 0) = darkPixels(Color::indexed(Black));
    const StrokeOptions options = layerStrokeOptions(layer);

    const Color pen = swatchColor(77);
    applyToLayer(layer, fillPixels(layer.cells, 0, 0, pen, options));
    CHECK(halfColours(layer.cells.at(0, 0)) == HalfColours{pen, pen});
    CHECK(halfColours(layer.cells.at(1, 0)) == HalfColours{pen, pen});
    CHECK(halfColours(layer.cells.at(2, 0)) == HalfColours{nearBlack, nearBlack});
    CHECK(halfColours(layer.cells.at(3, 0)) == HalfColours{Color::indexed(Black), Color::indexed(Black)});

    // an RGB region floods as itself, not as the palette colour nearest it
    applyToLayer(layer, fillPixels(layer.cells, 2, 1, Color::indexed(Red), options));
    CHECK(halfColours(layer.cells.at(1, 0)) == HalfColours{pen, pen});
    CHECK(halfColours(layer.cells.at(2, 0)) == HalfColours{Color::indexed(Red), Color::indexed(Red)});
    CHECK(halfColours(layer.cells.at(3, 0)) == HalfColours{Color::indexed(Black), Color::indexed(Black)});
}

TEST_CASE("layerColours reads a pixel layer's colours as they are, layerPixels the nearest of the 16 (#750)",
          "[layers][pixels]") {
    const Color colour = penColour();
    const Color red = Color::indexed(Red);
    Cell c = setLayerPixel(transparentCell(), false, colour);
    CHECK(layerColours(c) == LayerColours{colour, std::nullopt});
    CHECK(layerPixels(c) == LayerPixels{colour.paletteIndex(), std::nullopt});
    c = setLayerPixel(c, true, red);
    CHECK(layerColours(c) == LayerColours{colour, red});
    CHECK(pixelLayerCell(layerColours(c)) == c);
    c = setLayerPixel(c, false, std::nullopt);
    CHECK(layerColours(c) == LayerColours{std::nullopt, red});
    // a palette colour reads and writes as it did
    CHECK(setLayerPixel(transparentCell(), true, Color::indexed(Yellow)) ==
          setLayerPixel(transparentCell(), true, std::uint8_t(Yellow)));
    CHECK(pixelLayerCell(LayerPixels{LightRed, Blue}) ==
          pixelLayerCell(LayerColours{Color::indexed(LightRed), Color::indexed(Blue)}));
}
