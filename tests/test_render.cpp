// Renderer unit tests: glyph width, the 9th column, iCE vs blink colours,
// 24-bit colours, scaling and the bundled font.

#include "util.h"

#include "blockwright/cp437.h"
#include "blockwright/glyph_sets.h"
#include "blockwright/render.h"
#include "unifont.h"  // render/src: the bitmaps the wide and cluster cases expect

#include <catch2/catch_test_macros.hpp>

#include <QCryptographicHash>
#include <QImage>

#include <stdexcept>
#include <vector>

using namespace bw;

namespace {

QRgb q(Rgb c) { return qRgb(c.r, c.g, c.b); }

Glyph cluster(std::vector<char32_t> cps) {
    const std::optional<Glyph> g = clusterPool().intern(cps, PoolCap::Capped);
    REQUIRE(g);
    return *g;
}

} // namespace

TEST_CASE("wide glyphs and clusters match their golden render", "[golden]") {
#ifdef BW_BUNDLED_UNIFONT
    // A row of the cases above, at 9 and 8 pixels: tests/data/render/unifont/,
    // made from the bundled Unifont 18.0.01 (a system Unifont may draw them
    // otherwise). BW_WRITE_GOLDENS=1 writes them afresh.
    Canvas cv(10, 2);
    const Color fg = Color::indexed(White), bg = Color::indexed(Blue);
    const Glyph row[10] = {U'中', Glyph::continuation(), U'文', Glyph::continuation(), U'中',
                           cluster({U'q', 0x303}), cluster({U'e', 0x301}), U'Ж', char32_t(0x1F600), U'A'};
    for (int x = 0; x < 10; ++x) {
        cv.at(x, 0) = Cell{row[x], fg, bg, 0, false};
        cv.at(x, 1) = Cell{row[x], Color::indexed(Black), Color::indexed(x % 2 ? Grey : Yellow), 0, false};
    }
    cv.at(9, 1).ch = 0xE000;
    for (int gw : {8, 9}) {
        const QImage img = renderCanvas(cv, gw);
        const auto path = bwtest::dataDir() / "render" / "unifont" / ("wide-" + std::to_string(gw) + ".png");
        if (qEnvironmentVariableIsSet("BW_WRITE_GOLDENS"))
            REQUIRE(img.save(QString::fromStdString(path.string())));
        const QImage want(QString::fromStdString(path.string()));
        REQUIRE(!want.isNull());
        CHECK(img == want.convertToFormat(img.format()));
    }
#else
    SKIP("built against a system Unifont");
#endif
}
