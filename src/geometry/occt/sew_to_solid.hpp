#pragma once

// Must come before any OCCT header (see the file).
#include "geometry/occt/windows_prelude.hpp"
// clang-format off: keep the prelude first
#include "geometry/occt/progress.hpp"
#include "geometry/occt/shape.hpp"
// clang-format on

namespace geometry::occt
{
    /**
     * @brief Sews `shape`'s faces (see Shape::toBRep(); a mesh shape has no
     * real faces to sew) into closed solids - one per watertight connected
     * group of faces, all held in one compound Shape.
     *
     * This is what lets a later BRepAlgoAPI_Splitter result be told apart
     * into its separate pieces by TopAbs_SOLID: OCCT keeps an edge shared
     * between two solids that merely touch (e.g. two neighboring cells of a
     * grid split), so face/edge adjacency alone cannot tell "one piece cut
     * in two" from "two pieces that happen to touch" - only the solid
     * boundary itself can, and only once the input was sewn into one.
     *
     * @param shape A B-Rep shape (see Shape::toBRep()).
     * @param tolerance How far two vertices/edges can sit apart and still be
     * sewn together (mm); OCCT's own default.
     * @param progress Receives the progress of the sewing; a user break on
     * it cancels the operation.
     * @throws std::invalid_argument if `shape` is null.
     * @throws std::runtime_error if cancelled, or for any of the three mesh
     * defects the report's "qualité des maillages en entrée" point calls
     * out: a hole (free edges remain after sewing), duplicated geometry (an
     * edge ends up shared by more than two faces), or inverted normals (a
     * resulting solid integrates to a negative volume). None of these are
     * silently repaired - this function only validates.
     */
    [[nodiscard]] Shape sewToSolid(const Shape&         shape,
                                   double               tolerance = 1.0e-6,
                                   const ProgressRange& progress  = ProgressRange());
} // namespace geometry::occt
