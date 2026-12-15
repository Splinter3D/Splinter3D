#pragma once

// Must come before any OCCT header (see the file).
#include "geometry/occt/windows_prelude.hpp"
// clang-format off: keep the prelude first
#include "geometry/occt/grid_split.hpp"
// clang-format on

#include <Bnd_OBB.hxx>
#include <vector>

namespace geometry::occt
{
    /**
     * @brief Candidate cutting planes through `box`'s own three local axes,
     * spaced `step` apart across each axis's full extent (interior cuts
     * only - one right at the edge would leave a degenerate sliver piece).
     *
     * This is the simplified first increment of the report's section 1.5
     * candidate set: just the OBB's own 3 axes, not yet the 129 normals of
     * a thrice-subdivided octahedron Chopper also tries (see
     * scored_bsp_split.hpp's header comment on what else is deferred).
     *
     * @throws std::invalid_argument if `step` is not strictly positive.
     */
    [[nodiscard]] std::vector<GridPlane> candidatePlanes(const Bnd_OBB& box, double step);
} // namespace geometry::occt
