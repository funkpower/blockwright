// Drawing with a document's own palette and font (#497, PLAN §8, Palettes):
// render, the canvas renderer, and a golden PNG of an XBIN with a palette
// and a font of its own.

#include "util.h"

#include "blockwright/canvas_renderer.h"
#include "blockwright/render.h"
#include "blockwright/xbin.h"

#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <QImage>

#include <map>

using namespace bw;

namespace {

std::string xbinFixture() { return bwtest::readFile(bwtest::dataDir() / "xbin" / "tux-palette-font.xb"); }

} // namespace

TEST_CASE("the golden render of an XBIN with its own palette and font", "[render][palette][font]") {
    const AnsiDocument d = parseXbin(xbinFixture());
    const QImage golden(QString::fromStdString((bwtest::dataDir() / "xbin" / "tux-palette-font.png").string()));
    REQUIRE_FALSE(golden.isNull());
    CHECK(renderDocument(d) == golden.convertToFormat(QImage::Format_RGB32));
}
