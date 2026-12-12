#pragma once

// Regions of many rects. QRegion's |= one rect at a time is quadratic in
// the rects already there, and a scattered change (a layer with a hole on
// every third diagonal) is hundreds of thousands of them: these unite them
// pairwise instead.

#include <QRect>
#include <QRegion>

#include <cstddef>
#include <vector>

namespace bw {

// The union of `rects`. Fastest with them in reading order (top, then left).
inline QRegion uniteRects(const std::vector<QRect>& rects) {
    std::vector<QRegion> parts(rects.begin(), rects.end());
    for (std::size_t step = 1; step < parts.size(); step *= 2)
        for (std::size_t i = 0; i + step < parts.size(); i += 2 * step)
            parts[i] |= parts[i + step];
    return parts.empty() ? QRegion() : parts.front();
}

// The union of `f` applied to each of `region`'s rects.
template <class F>
QRegion mapRects(const QRegion& region, F f) {
    std::vector<QRect> rects;
    rects.reserve(std::size_t(region.rectCount()));
    for (const QRect& r : region)
        rects.push_back(f(r));
    return uniteRects(rects);
}

} // namespace bw
