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
    /// A model's shape (see geometry::occt::Shape).
    using Shape = geometry::occt::Shape;

    /// A model's placement (see geometry::occt::Transform).
    using Transform = geometry::occt::Transform;

    /// Fast ray picking on a model's triangles (see geometry::occt::MeshPickIndex).
    using MeshPickIndex = geometry::occt::MeshPickIndex;

    using geometry::occt::fromTrsf;
    using geometry::occt::placeInGroup;
    using geometry::occt::toTrsf;
    using geometry::occt::withRotationDelta;
    using geometry::occt::withTranslationDelta;
} // namespace application::service
