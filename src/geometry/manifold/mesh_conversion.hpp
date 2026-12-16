#pragma once

// Must come before any OCCT header (see geometry/occt/windows_prelude.hpp).
#include "geometry/occt/windows_prelude.hpp"
// clang-format off: keep the prelude first
#include "geometry/occt/shape.hpp"
// clang-format on

#include <manifold/manifold.h>

// This namespace shares its last component with the ::manifold library
// itself (manifold::Manifold etc.) - unqualified use of that type from
// inside geometry::manifold needs a leading `::` (::manifold::Manifold),
// same as everywhere else in this file and its .cpp.
namespace geometry::manifold
{
    /**
     * @brief Converts a mesh Shape (see geometry::occt::Shape::fromMesh(),
     * ::mesh()) to a ::manifold::Manifold, for the fast split/boolean
     * operations in manifold_split.hpp - the path around OCCT's own
     * BRepAlgoAPI_Splitter being too slow to score hundreds of grid-split
     * candidates per piece (see CUTTING_NOTES.txt's "checking at real
     * scale" section).
     *
     * The input must already be a valid, closed, manifold triangle mesh;
     * this function does not check or repair that itself - see the
     * resulting ::manifold::Manifold's own Status().
     *
     * @throws std::invalid_argument if `shape` is not a mesh shape (see
     * Shape::mesh()).
     */
    [[nodiscard]] ::manifold::Manifold toManifold(const occt::Shape& shape);

    /**
     * @brief The reverse of toManifold(): a mesh Shape (see
     * Shape::fromMesh()) built from `mesh`'s own triangulation, in single
     * precision - matching how every other mesh shape in this project is
     * stored (STL files hold floats; nothing is lost - see
     * geometry/README.md).
     *
     * @throws std::runtime_error if `mesh` has no geometry (a degenerate
     * split candidate - too thin a sliver to keep anything - can still
     * report Status() == NoError with zero vertices or triangles).
     */
    [[nodiscard]] occt::Shape fromManifold(const ::manifold::Manifold& mesh);
} // namespace geometry::manifold
