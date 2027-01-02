#pragma once

#include "geometry/section/math.hpp"
#include "geometry/section/monitor.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace geometry::section
{
    /**
     * @brief A rectangle divided into square cells. Questions such as "how far
     * is the nearest wall, everywhere on this cut" are answered on one:
     * approximate, but always on the safe side, and at a cost that does
     * not depend on how intricate the outline is.
     */
    struct Grid
    {
        Vec2         origin;       // lower corner of cell (0, 0)
        double       cell   = 1.0; // side of a cell, mm
        std::int32_t width  = 0;
        std::int32_t height = 0;

        /**
         * @brief A grid over [min, max] and at least one cell more on every
         * side, of cells of the given size, or larger ones if that would take
         * more than maxSide on a side.
         */
        [[nodiscard]] static Grid covering(const Vec2& min, const Vec2& max, double cell, std::int32_t maxSide);

        [[nodiscard]] std::size_t count() const noexcept
        {
            return static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        }

        [[nodiscard]] std::size_t index(std::int32_t x, std::int32_t y) const noexcept
        {
            return static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
        }

        [[nodiscard]] Vec2 center(std::int32_t x, std::int32_t y) const noexcept
        {
            return {origin.x + (static_cast<double>(x) + 0.5) * cell, origin.y + (static_cast<double>(y) + 0.5) * cell};
        }

        [[nodiscard]] Vec2 center(std::size_t number) const noexcept
        {
            const auto w = static_cast<std::size_t>(width);
            return center(static_cast<std::int32_t>(number % w), static_cast<std::int32_t>(number / w));
        }

        /** @brief The column (row) a coordinate falls in, brought back to the nearest one if outside. */
        [[nodiscard]] std::int32_t column(double x) const noexcept;
        [[nodiscard]] std::int32_t row(double y) const noexcept;
    };

    /** @brief One mark per cell of a grid: 0, or not. */
    using Marks = std::vector<std::uint8_t>;

    /** @brief Marks every cell a convex polygon touches, however little. One or two points work too. */
    void markConvex(const Grid& grid, std::span<const Vec2> polygon, Marks& marks);

    /** @brief A directed piece of outline, with the inside on its left. */
    struct OutlineEdge
    {
        Vec2 from;
        Vec2 to;
    };

    /** @brief Marks the cells whose centre is inside a closed outline (winding number other than 0). */
    void markInside(const Grid& grid, std::span<const OutlineEdge> outline, Marks& marks);

    /**
     * @brief For each cell, a distance (mm) no point of a marked cell is
     * closer than from its centre; 0 for marked cells.
     *
     * Marked with markConvex(), obstacles therefore are at least that far.
     * Exact Euclidean distance transform between cell centres (Felzenszwalb
     * and Huttenlocher), minus half a cell's diagonal.
     */
    [[nodiscard]] std::vector<float> distanceToMarks(const Grid& grid, const Marks& marks, const Monitor& monitor = {});

    /**
     * @brief Numbers the groups of touching cells (by a side) that are not 0
     * in `cells` from 1; 0 stays 0. Returns how many there are.
     */
    std::int32_t labelGroups(const Grid& grid, const Marks& cells, std::vector<std::int32_t>& labels);

    /** @brief A triangle cut to heights between two values: a convex polygon of up to 5 points, seen from above. */
    struct Slice
    {
        std::array<Vec2, 7> points{};
        std::size_t         size = 0;

        [[nodiscard]] std::span<const Vec2> polygon() const noexcept
        {
            return {points.data(), size};
        }

        [[nodiscard]] double area() const noexcept;
    };

    /**
     * @brief The part of a triangle with low <= height <= high. `flat` are its
     * corners seen from above, `heights` how high each is.
     */
    [[nodiscard]] Slice sliceTriangle(const std::array<Vec2, 3>& flat, const std::array<double, 3>& heights, double low, double high);
} // namespace geometry::section
