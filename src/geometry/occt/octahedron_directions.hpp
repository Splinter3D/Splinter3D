#pragma once

// Must come before any OCCT header (see windows_prelude.hpp).
#include "geometry/occt/windows_prelude.hpp"

#include <gp_Dir.hxx>
#include <vector>

namespace geometry::occt
{
    /**
     * @brief The report's section 1.5 candidate directions: a regular
     * octahedron's vertices, subdivided 3 times (each triangular face
     * split into 4 at its edge midpoints, each new vertex renormalized
     * onto the unit sphere - a geodesic sphere, the same technique often
     * called an "icosphere" when starting from an icosahedron instead),
     * with one of each antipodal pair (n and -n: the same cutting plane,
     * just the opposite normal) kept.
     *
     * 129 directions - matching the report's own count exactly without
     * that number ever being hardcoded here, a good independent
     * confirmation this is the construction it means (3 subdivisions of
     * an octahedron give 258 vertices by Euler's formula; half of that,
     * after removing one of each antipodal pair, is 129).
     *
     * This is a fixed set, independent of any shape - the report adds a
     * piece's own OBB axes as separate, per-piece extra candidates (see
     * candidatePlanes()), not folded into this one. Computed once on
     * first use and cached; cheap enough afterwards to call freely.
     */
    [[nodiscard]] const std::vector<gp_Dir>& octahedronDirections();
} // namespace geometry::occt
