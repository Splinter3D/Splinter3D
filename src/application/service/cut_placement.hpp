#pragma once

#include "application/service/scene_geometry.hpp"

#include <array>
#include <cstddef>
#include <utility>

namespace application::service
{
    /**
     * @brief A cutting plane as someone places it: across an axis of the
     * scene, so far along it, and tilted. Everything else is worked out from
     * the box around what is to be cut.
     */
    struct CutPlacement
    {
        /** @brief How far it can be tilted each way, degrees: beyond, it is across another axis. */
        static constexpr double kMostTilt = 60.0;

        std::size_t           axis     = 2;   // 0: X, 1: Y, 2: Z
        double                position = 0.0; // along the axis, mm: where the plane crosses the line through the middle of the box
        std::array<double, 2> tilts{};        // degrees: around the next axis (Y after X, X after Z), then around the one after

        /** @brief Straight across the longest side of a box, in its middle. */
        [[nodiscard]] static CutPlacement across(const Box3& box);
        /** @brief Straight across an axis, in the middle of a box. */
        [[nodiscard]] static CutPlacement across(const Box3& box, std::size_t axis);

        /** @brief Unit vector; on the side of the axis. */
        [[nodiscard]] Vec3 normal() const;
        /** @brief The point of the plane on the line through the middle of the box. */
        [[nodiscard]] Vec3 center(const Box3& box) const;
        /** @brief The plane, in the scene. */
        [[nodiscard]] Plane plane(const Box3& box) const;
        /** @brief The positions between which the plane touches the box. */
        [[nodiscard]] std::pair<double, double> range(const Box3& box) const;
        /** @brief Moves it along the axis to go through a point, or as far as range() allows. */
        void moveTo(const Vec3& point, const Box3& box);
        /** @brief The corners of a rectangle on the plane, a little larger than the box seen along the plane's normal: what to draw. */
        [[nodiscard]] std::array<Vec3, 4> outline(const Box3& box) const;

        friend bool operator==(const CutPlacement&, const CutPlacement&) = default;
    };

    /** @brief Whether a plane of the scene goes through a box placed there. */
    [[nodiscard]] bool crosses(const Plane& plane, const Box3& box, const Transform& placement);
} // namespace application::service
