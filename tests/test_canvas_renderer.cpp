// The GUI's atlas renderer: it must draw exactly what renderCanvas (the
// CLI's PNG renderer) draws, at any zoom, and repaint only dirty cells.

#include "util.h"

#include "blockwright/canvas_renderer.h"

#include <catch2/catch_test_macros.hpp>

#include <QPainter>

#include <algorithm>
#include <array>

using namespace bw;
namespace fs = std::filesystem;

namespace {

// What the renderer paints for the whole canvas at `zoom`, into an RGB32
// image like renderCanvas's.
QImage paintAll(CanvasRenderer& r, int zoom) {
    QImage img(r.imageSize() * zoom, QImage::Format_RGB32);
    img.fill(Qt::magenta);
    QPainter p(&img);
    r.paint(p, QRect(QPoint(0, 0), r.imageSize()), QPoint(0, 0), zoom);
    return img;
}

bool same(const QImage& a, const QImage& b) {
    return a.convertToFormat(QImage::Format_RGB32) == b.convertToFormat(QImage::Format_RGB32);
}

} // namespace

TEST_CASE("the atlas renderer agrees with renderCanvas on the golden pieces") {
    std::vector<fs::path> pieces;
    for (const auto& e : fs::directory_iterator(bwtest::dataDir() / "golden"))
        if (e.path().extension() == ".ans")
            pieces.push_back(e.path());
    std::sort(pieces.begin(), pieces.end());
    REQUIRE(pieces.size() >= 10);
    for (const auto& path : pieces) {
        DYNAMIC_SECTION(path.filename().string()) {
            const AnsiDocument doc = parseAnsi(bwtest::readFile(path));
            for (int gw : {8, 9}) {
                AtlasRenderer r;
                r.setCanvas(&doc.canvas, gw);
                r.setIceColours(doc.ice);
                for (int zoom : {1, 2}) {
                    INFO("width " << gw << " zoom " << zoom);
                    CHECK(same(paintAll(r, zoom), renderCanvas(doc.canvas, gw, zoom)));
                }
            }
        }
    }
}

TEST_CASE("dirty tracking repaints only the cells marked") {
    Canvas cv(10, 5);
    AtlasRenderer r;
    r.setCanvas(&cv, 8);
    CHECK(r.dirtyCells() == QRegion(0, 0, 10, 5));  // a new canvas is all dirty
    CHECK(r.flush() == QRegion(0, 0, 10, 5));
    CHECK(r.dirtyCells().isEmpty());
    CHECK(r.flush().isEmpty());

    // Change two cells but mark only one: only that one is repainted.
    cv.at(3, 2) = Cell{U'X', Color::indexed(White), Color::indexed(Red), 0, false};
    cv.at(7, 4) = Cell{U'Y', Color::indexed(White), Color::indexed(Green), 0, false};
    r.markDirty(QRegion(3, 2, 1, 1));
    CHECK(r.dirtyCells() == QRegion(3, 2, 1, 1));
    CHECK(r.flush() == QRegion(3, 2, 1, 1));
    const QImage want = renderCanvas(cv, 8);
    const QImage& cache = r.cache();
    CHECK(same(cache.copy(3 * 8, 2 * 16, 8, 16), want.copy(3 * 8, 2 * 16, 8, 16)));
    CHECK_FALSE(same(cache.copy(7 * 8, 4 * 16, 8, 16), want.copy(7 * 8, 4 * 16, 8, 16)));  // not marked: stale
    CHECK(same(cache.copy(7 * 8, 4 * 16, 8, 16), renderCanvas(Canvas(1, 1), 8)));

    r.markDirty(QRegion(7, 4, 1, 1));
    r.flush();
    CHECK(same(r.cache(), want));

    // Cells off the canvas are ignored.
    r.markDirty(QRegion(8, 3, 5, 5));
    CHECK(r.dirtyCells() == QRegion(8, 3, 2, 2));
}
