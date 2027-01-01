#pragma once

#include "application/service/model_loads.hpp"
#include "application/service/scene_geometry.hpp"
#include "geometry/section/hand_joint.hpp"
#include "geometry/section/solids.hpp"
#include "geometry/section/unite.hpp"

/**
 * @file shaping.hpp
 * @brief What models are shaped and put together with by hand: see docs/EDITING.md.
 */

namespace application::service
{
    // Shapes to start from, or to take out of a model.
    using geometry::section::Solid;
    using geometry::section::SolidKind;

    // What is left of two models: one without the other, or what both have.
    using geometry::section::Combination;

    // A joint between two parts.
    using geometry::section::HandJoint;
    using geometry::section::HandJointKind;

    /** @brief A round hole into a model. */
    struct Drill
    {
        double diameter = 5.0;  // mm
        double depth    = 10.0; // mm; 0 to come out on the other side
    };

    /** @brief From a point of a model to another, on the same one or not. */
    struct Measure
    {
        double distance = 0.0; // mm
        Vec3   along;          // mm along each axis of the scene, never negative
        double angle = 0.0;    // degrees between the two sides: 0 if they are parallel
    };

    [[nodiscard]] Measure measure(const SurfacePoint& from, const SurfacePoint& to);
} // namespace application::service
