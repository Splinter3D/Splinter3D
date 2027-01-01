#pragma once

#include "geometry/section/build_volume.hpp"
#include "geometry/section/math.hpp"

#include <cstddef>
#include <span>
#include <vector>

namespace geometry::section
{
    /** @brief Where a part goes: which plate (one print), and its centre from the plate's. */
    struct PlatePosition
    {
        std::size_t plate = 0;
        Vec2        center;
    };

    /**
     * @brief Spreads parts over as few plates as it easily can, in rows,
     * `gap` mm apart.
     *
     * @param sizes Width and depth of each part; each must fit the bed alone.
     */
    [[nodiscard]] std::vector<PlatePosition> arrangeOnPlates(std::span<const Vec2> sizes, const BuildVolume& volume, double gap);
} // namespace geometry::section
