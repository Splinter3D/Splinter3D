#pragma once

#include "geometry/section/math.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace geometry::section
{
    /** @brief Shape of a printer's bed. */
    enum class BedShape : std::uint8_t
    {
        Rectangular,
        Round, // delta printers: width is the diameter
    };

    /** @brief The space a printer can print in, mm. */
    struct BuildVolume
    {
        double   width  = 220.0; // along X; the diameter of a round bed
        double   depth  = 220.0; // along Y; same as width for a round bed
        double   height = 250.0;
        BedShape shape  = BedShape::Rectangular;

        /** @brief What is left after keeping `margin` clear on each side of the bed, and above. */
        [[nodiscard]] BuildVolume shrunk(double margin) const;

        [[nodiscard]] bool empty() const noexcept
        {
            return width <= 0.0 || depth <= 0.0 || height <= 0.0;
        }

        friend bool operator==(const BuildVolume&, const BuildVolume&) = default;
    };

    /**
     * @brief The angle (radians) to turn a flat shape by so that it fits on
     * the bed, the smallest that leaves the most room; empty if none does.
     *
     * @param outline Points around the shape (at least its convex hull's).
     */
    [[nodiscard]] std::optional<double> yawToFit(const BuildVolume& volume, std::span<const Vec2> outline);

    /** @brief Whether a box fits in some way: any side down, turned by any angle. */
    [[nodiscard]] bool fits(const BuildVolume& volume, const Vec3& size);

    /**
     * @brief Whether a box fits lying down, its thinnest side up: the way
     * flat parts need the least support.
     */
    [[nodiscard]] bool liesDown(const BuildVolume& volume, const Vec3& size);

    /**
     * @brief Roughly how many parts a box has to be cut into to fit: 1 if it
     * fits(). Each cut takes `reach` from the room there is for the part under
     * it, whose joints stick out by that much.
     */
    [[nodiscard]] int piecesNeeded(const BuildVolume& volume, const Vec3& size, double reach);

    /** @brief As piecesNeeded(), if all of them have to fit lying down: see liesDown(). */
    [[nodiscard]] int piecesLyingDown(const BuildVolume& volume, const Vec3& size, double reach);

    /** @brief The corners of a flat shape's convex hull, counter-clockwise. */
    [[nodiscard]] std::vector<Vec2> convexHull(std::vector<Vec2> points);
} // namespace geometry::section
