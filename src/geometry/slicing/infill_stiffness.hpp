#pragma once

#include "geometry/section/cube_element.hpp"
#include "geometry/slicing/toolpaths.hpp"

namespace geometry::slicing
{
    /**
     * @brief How sparse infill gives on the whole, upright and sideways.
     *
     * Worked out from where each pattern puts its lines, as finite elements of
     * a piece of it that repeats (see docs/SECTIONING.md). Which way a pattern
     * is turned around the vertical is left out: what is kept is halfway
     * between what it would be if strained alike all around, and if loaded
     * alike. Not measured on prints.
     *
     * @param share Of it that is plastic, 0 to 1.
     */
    [[nodiscard]] section::LayeredStiffness stiffnessOf(Pattern pattern, double share);
} // namespace geometry::slicing
