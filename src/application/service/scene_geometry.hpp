#pragma once

#include "geometry/occt/mesh_pick_index.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/occt/transform.hpp"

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

    using geometry::occt::fromTrsf;
    using geometry::occt::placeInGroup;
    using geometry::occt::toTrsf;
    using geometry::occt::withRotationDelta;
    using geometry::occt::withTranslationDelta;
} // namespace application::service
