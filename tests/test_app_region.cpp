// app/region.h: the pairwise union of many rects is the union of the same
// rects added one at a time (#753).

#include "region.h"

#include <catch2/catch_test_macros.hpp>

#include <random>
#include <vector>

using namespace bw;

namespace {

QRegion oneAtATime(const std::vector<QRect>& rects) {
    QRegion out;
    for (const QRect& r : rects)
        out |= r;
    return out;
}

} // namespace

TEST_CASE("uniteRects is the union of its rects in any order", "[region]") {
    CHECK(uniteRects({}).isEmpty());
    CHECK(uniteRects({QRect(1, 2, 3, 4)}) == QRegion(1, 2, 3, 4));
    std::mt19937 rng(753);
    for (int round = 0; round < 50; ++round) {
        std::uniform_int_distribution<int> count(1, 300), at(-5, 40), size(1, 6);
        std::vector<QRect> rects;
        for (int n = count(rng); n > 0; --n)
            rects.emplace_back(at(rng), at(rng), size(rng), size(rng));
        INFO("round " << round);
        CHECK(uniteRects(rects) == oneAtATime(rects));
    }
}

TEST_CASE("mapRects maps each rect of a scattered region and unites them", "[region]") {
    // a hole on every third diagonal: runs of two cells on every row
    std::vector<QRect> cells;
    for (int y = 0; y < 30; ++y)
        for (int x = 0; x < 40; ++x)
            if ((x + y) % 3 != 0)
                cells.emplace_back(x, y, 1, 1);
    const QRegion region = oneAtATime(cells);
    REQUIRE(region.rectCount() > 30);
    const auto widen = [](const QRect& r) { return r.adjusted(-1, 0, 1, 0); };
    QRegion expected;
    for (const QRect& r : region)
        expected |= widen(r);
    CHECK(mapRects(region, widen) == expected);
    const auto scale = [](const QRect& r) { return QRect(r.x() * 8, r.y() * 16, r.width() * 8, r.height() * 16); };
    QRegion scaled;
    for (const QRect& r : region)
        scaled |= scale(r);
    CHECK(mapRects(region, scale) == scaled);
    CHECK(mapRects(QRegion(), widen).isEmpty());
}
