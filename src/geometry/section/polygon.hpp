#pragma once

#include "geometry/section/math.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace geometry::section
{
    /** @brief A closed outline, as indices into an array of points (its last point joins its first). */
    using Loop = std::vector<std::uint32_t>;

    /** @brief A flat area: one outline, counter-clockwise, minus the holes in it, clockwise. */
    struct Region
    {
        Loop              outer;
        std::vector<Loop> holes;
        double            area = 0.0; // holes deducted; negative if the outline is clockwise (see groupLoops())
    };

    /** @brief Area enclosed: positive for a counter-clockwise loop, negative for a clockwise one. */
    [[nodiscard]] double signedArea(std::span<const Vec2> points, std::span<const std::uint32_t> loop);

    /** @brief How many times a loop winds around p, counter-clockwise (0: p is outside). */
    [[nodiscard]] int windingNumber(std::span<const Vec2> points, std::span<const std::uint32_t> loop, const Vec2& p);

    /**
     * @brief Sorts loops into regions: each clockwise loop is a hole of the
     * smallest counter-clockwise one around it. A hole with nothing around it
     * (a surface facing inwards) becomes a region of its own, of negative area.
     */
    [[nodiscard]] std::vector<Region> groupLoops(std::span<const Vec2> points, std::vector<Loop> loops);

    /**
     * @brief Cuts a region into triangles that turn the way its outline does.
     *
     * Every edge of the region is an edge of exactly one triangle, whatever
     * the input: points in line are kept (a mesh sharing them would get a
     * crack otherwise), and an outline that crosses itself is still filled,
     * with some triangles overlapping. A surface capped with them is
     * therefore always closed.
     *
     * Ear clipping; which side of a line a point is on is computed exactly, on
     * coordinates rounded to a billionth of the region's size.
     */
    [[nodiscard]] std::vector<std::array<std::uint32_t, 3>> triangulate(std::span<const Vec2> points, const Region& region);
} // namespace geometry::section
