#pragma once

#include "geometry/section/cut.hpp"
#include "geometry/section/math.hpp"
#include "geometry/section/mesh.hpp"

#include <cstdint>

/**
 * @file solids.hpp
 * @brief Simple solids, as closed meshes: to add to a scene, or to take out of a model.
 */

namespace geometry::section
{
    enum class SolidKind : std::uint8_t
    {
        Box,      // along X, along Y, height
        Cylinder, // diameter, height
        Cone,     // diameter at the bottom, diameter at the top, height
        Sphere,   // diameter
        Tube,     // diameter, diameter of the hole, height
    };

    /** @brief A solid standing on z = 0 around the Z axis; what its sizes are depends on its kind. */
    struct Solid
    {
        SolidKind kind = SolidKind::Box;
        Vec3      sizes{20.0, 20.0, 20.0}; // mm

        /** @brief Whether there is such a solid: no size is null, and a tube's hole is smaller than it is. */
        [[nodiscard]] bool isPossible() const noexcept;
    };

    /** @throws std::invalid_argument if it is not possible. */
    [[nodiscard]] Mesh meshOf(const Solid& solid);

    /** @brief A solid as rings along the normal of a plane through a point (see Loft), closed at both ends; each ring must be convex. */
    [[nodiscard]] Mesh meshOf(const Loft& loft, const Vec3& at, const Vec3& normal);

    /** @brief What to take out of a model for a round hole into it from a point of its surface, a little over that surface to go through it. */
    [[nodiscard]] Mesh holeAt(const Vec3& at, const Vec3& normal, double diameter, double depth);
} // namespace geometry::section
