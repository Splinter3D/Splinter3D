#pragma once

#include "geometry/section/math.hpp"
#include "geometry/slicing/region.hpp"

#include <vector>

namespace geometry::slicing
{
    /**
     * @brief Parallel lines that fill a region, back and forth.
     *
     * Lines are at the same places whatever the region, so those of a layer lie on those of another.
     *
     * @param angle Of the lines, radians.
     * @param spacing Between lines, mm.
     * @param isJoined Whether a line goes on with the next one where their ends are close.
     * @param shift How far across they are moved, mm.
     */
    [[nodiscard]] std::vector<std::vector<section::Vec2>> linesIn(const Region& region, double angle, double spacing, bool isJoined, double shift = 0.0);

    /** @brief The angle along which a region is crossed by the shortest lines: that of a bridge. */
    [[nodiscard]] double shortestWayAcross(const Region& region);
} // namespace geometry::slicing
