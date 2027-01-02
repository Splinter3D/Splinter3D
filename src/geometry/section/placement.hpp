#pragma once

#include "geometry/occt/transform.hpp"
#include "geometry/section/math.hpp"

namespace geometry::section
{
    /** @brief A rotation, then a move. */
    struct Placement
    {
        Rotation rotation;
        Vec3     move;

        [[nodiscard]] Vec3 operator()(const Vec3& p) const noexcept
        {
            return rotation * p + move;
        }

        /** @brief first, then this one. */
        [[nodiscard]] Placement after(const Placement& first) const noexcept;
    };

    /** @brief The placement that undoes another. */
    [[nodiscard]] Placement inverse(const Placement& placement) noexcept;

    /** @brief A share of the way from one to another: straight on, turning evenly the shortest way. */
    [[nodiscard]] Placement between(const Placement& from, const Placement& to, double share);

    /** @brief The same placement, as models of a scene have it. */
    [[nodiscard]] occt::Transform toTransform(const Placement& placement);
    [[nodiscard]] Placement       fromTransform(const occt::Transform& transform);
} // namespace geometry::section
