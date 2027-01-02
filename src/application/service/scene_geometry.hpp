#pragma once

#include "geometry/occt/mesh_pick_index.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/occt/transform.hpp"
#include "geometry/paint/stroke.hpp"
#include "geometry/paint/surface.hpp"
#include "geometry/section/build_volume.hpp"
#include "geometry/section/cut.hpp"
#include "geometry/section/math.hpp"
#include "geometry/section/placement.hpp"
#include "geometry/section/stretch.hpp"

/**
 * @file scene_geometry.hpp
 * @brief The geometry types and helpers ui/ works with, as application/
 * exposes them: ui/ never includes geometry/ itself (it calls application/,
 * which calls geometry/).
 */

namespace application::service
{
    // A model's shape, its placement, and fast ray picking on its triangles.
    using geometry::occt::MeshPickIndex;
    using geometry::occt::Shape;
    using geometry::occt::Transform;

    // The space a printer can print in.
    using geometry::section::BedShape;
    using geometry::section::BuildVolume;

    // Places in the scene, and where a model is cut.
    using geometry::section::Box3;
    using geometry::section::Plane;
    using geometry::section::Vec3;

    // Their size: exactly how large they are, and how they are made another.
    using geometry::section::axisVector;
    using geometry::section::boxAround;
    using geometry::section::Linear;
    using geometry::section::scaling;
    using geometry::section::stretched;

    // What a brush goes over.
    using geometry::paint::Stroke;

    // Places on the way from one to another.
    using geometry::section::between;
    using geometry::section::inverse;
    using geometry::section::Placement;
    using geometry::section::Rotation;
    using geometry::section::toTransform;

    /** @brief Where a transform puts points. */
    [[nodiscard]] inline geometry::section::Placement placementOf(const Transform& transform)
    {
        return geometry::section::fromTransform(transform);
    }

    using geometry::occt::fromTrsf;
    using geometry::occt::placeInGroup;
    using geometry::occt::toTrsf;
    using geometry::occt::withRotationDelta;
    using geometry::occt::withTranslationDelta;
} // namespace application::service
