#pragma once

// Must come before any OCCT header (see geometry/occt/windows_prelude.hpp).
#include "geometry/occt/windows_prelude.hpp"
// clang-format off: keep the prelude first
#include "geometry/occt/grid_split.hpp"
#include "geometry/occt/shape.hpp"
// clang-format on

#include <Bnd_OBB.hxx>
#include <gp_Dir.hxx>
#include <utility>
#include <vector>

namespace geometry::manifold
{
    /**
     * @brief Splits mesh shape `shape` by the plane through the world
     * origin along `normal`, offset `originOffset` further along it (the
     * plane is every point p where p . normal == originOffset) - the fast
     * path BRepAlgoAPI_Splitter (see geometry/occt/grid_split.hpp,
     * bsp_split.hpp, ...) was always too slow to use for scoring hundreds
     * of grid-split candidates per piece (see CUTTING_NOTES.txt's
     * "checking at real scale" section). Internally: toManifold(),
     * ::manifold::Manifold::SplitByPlane(), fromManifold() on each half.
     *
     * @param shape A mesh shape (see Shape::mesh()) that is already a
     * valid, closed, manifold triangle mesh - this does not repair
     * anything itself (see sewToSolid() for the OCCT-side equivalent
     * validation; there is no mesh-side counterpart yet).
     * @return The two resulting mesh shapes, in no particular order
     * relative to `normal`'s direction.
     * @throws std::invalid_argument if `shape` is not a mesh shape.
     * @throws std::runtime_error if `shape`'s mesh is not valid for
     * Manifold (see ::manifold::Manifold::Status()), before or after the
     * split.
     */
    [[nodiscard]] std::pair<occt::Shape, occt::Shape> splitByPlane(const occt::Shape& shape, const gp_Dir& normal,
                                                                   double originOffset);

    /**
     * @brief Overload taking a GridPlane in `box`'s own frame (see
     * geometry::occt::gridPlanes(), candidatePlanes()) instead of a world
     * normal and offset - the direct drop-in replacement for
     * geometry::occt::splitOnGrid() wherever it was called with a single
     * plane, used throughout bsp_split.hpp/scored_bsp_split.hpp/
     * weighted_bsp_split.hpp/beam_search_split.hpp.
     *
     * @param box The same Bnd_OBB `plane` was computed from (see
     * candidatePlanes()); must be `shape`'s own OBB, same contract as
     * geometry::occt::splitOnGrid()'s `box` parameter.
     */
    [[nodiscard]] std::pair<occt::Shape, occt::Shape> splitByPlane(const occt::Shape& shape, const Bnd_OBB& box,
                                                                   const occt::GridPlane& plane);

    /**
     * @brief Separates `shape` into its disjoint connected pieces, one
     * Shape each - the mesh-side equivalent of
     * geometry::occt::connectedPieces(), via
     * ::manifold::Manifold::Decompose() instead of exploring TopAbs_SOLID
     * (there is no OCCT solid here to explore; a mesh shape alone has no
     * such boundary - see geometry/README.md on why that distinction
     * mattered for the OCCT path).
     *
     * @param shape A mesh shape (see Shape::mesh()); does not need to
     * already be a single connected piece.
     * @return One Shape per connected piece, in no particular order. A
     * single connected shape still returns exactly one piece.
     * @throws std::invalid_argument if `shape` is not a mesh shape.
     * @throws std::runtime_error if `shape`'s mesh is not valid for
     * Manifold (see ::manifold::Manifold::Status()).
     */
    [[nodiscard]] std::vector<occt::Shape> decompose(const occt::Shape& shape);

    /**
     * @brief A world-axis-aligned bounding box for mesh shape `shape`, as a
     * Bnd_OBB with identity axes (XDirection() = world X, etc.) so it stays
     * a drop-in match for everything that already takes one
     * (gridPlanes()/candidatePlanes()/fitsBuildVolume(), the GridPlane
     * overload of splitByPlane() above).
     *
     * This exists because BRepBndLib::AddOBB(), used everywhere else in
     * this project for a real oriented box, does not work correctly on a
     * mesh shape: a mesh Shape is one surface-less face carrying a bare
     * Poly_Triangulation with no real vertices/edges (see
     * geometry/README.md on Shape), and AddOBB's point-based method
     * silently returns a wrong, unrelated-looking box on a face shaped
     * like that - confirmed empirically, not a documented OCCT limitation.
     * Computed directly from the mesh's own node positions instead
     * (cheap, no OCCT topology involved), so this is always correct, but
     * it is only ever axis-aligned: a piece lying at some other angle gets
     * cut along the world's X/Y/Z here, not along its own natural
     * length/width/height the way the OCCT-solid path (gridPlanes() on a
     * real BRepBndLib::AddOBB) still does. A real point-cloud OBB (e.g. by
     * principal component analysis on the mesh's own nodes) would recover
     * that and is a reasonable thing to add later; this is the bounded fix
     * for now.
     *
     * @throws std::invalid_argument if `shape` is not a mesh shape, or its
     * mesh has no node.
     */
    [[nodiscard]] Bnd_OBB meshBoundingBox(const occt::Shape& shape);
} // namespace geometry::manifold
