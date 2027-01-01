#pragma once

#include "geometry/section/math.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <vector>

namespace geometry::section
{
    /**
     * @brief How high a shape is over the ground, seen from below: its lowest
     * point over each cell of a grid around it.
     */
    struct Footprint
    {
        static constexpr float kNothing = std::numeric_limits<float>::infinity();

        Box3               box; ///< the tightest around the shape, as it is turned
        std::size_t        columns = 0;
        std::size_t        rows    = 0;
        std::vector<float> lowest; ///< row by row from the lowest Y; kNothing where the shape is not

        /** @brief The lowest point over a cell that holds (x, y). */
        [[nodiscard]] float at(double x, double y) const noexcept
        {
            const Vec3 size = box.size();
            if (lowest.empty() || x < box.min.x || x > box.max.x || y < box.min.y || y > box.max.y)
                return kNothing;
            const auto cell = [](double off, double side, std::size_t count) { return side > 0.0 ? std::min(count - 1, static_cast<std::size_t>(off / side * static_cast<double>(count))) : 0; };
            return lowest[cell(y - box.min.y, size.y, rows) * columns + cell(x - box.min.x, size.x, columns)];
        }
    };
} // namespace geometry::section
