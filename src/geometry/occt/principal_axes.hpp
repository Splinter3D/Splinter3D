#pragma once

// Must come before any OCCT header (see the file).
#include "geometry/occt/windows_prelude.hpp"

#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <vector>

namespace geometry::occt
{
    /**
     * @brief Three mutually orthogonal unit directions, in no particular
     * order, as found by principalAxesOf().
     */
    struct PrincipalAxes
    {
        gp_Dir first;
        gp_Dir second;
        gp_Dir third;
    };

    /**
     * @brief Principal component analysis on `points`: the eigenvectors of
     * their covariance matrix (mean-centered, via OCCT's own math_Jacobi
     * symmetric eigensolver), giving the directions `points` is most and
     * least spread out along - the real, oriented equivalent of a
     * world-axis-aligned bounding box's axes, meant to replace
     * geometry::manifold::meshBoundingBox()'s axis-aligned stand-in once a
     * mesh's own node positions are passed in as `points`.
     *
     * The order of the three results carries no meaning (unlike an
     * eigenvalue's usual "most significant first" ranking) - nothing here
     * needs it, only three mutually orthogonal candidate axes.
     *
     * When `points` has no preferred direction (every eigenvalue equal -
     * e.g. a cube's own 8 corners, perfectly symmetric under every axis
     * permutation and sign flip), the three returned directions are still
     * mutually orthogonal and valid, just not meaningfully tied to any
     * particular orientation - PCA cannot recover an orientation that
     * is not actually there, and this does not try to fake one.
     *
     * @throws std::invalid_argument if `points` is empty.
     */
    [[nodiscard]] PrincipalAxes principalAxesOf(const std::vector<gp_Pnt>& points);
} // namespace geometry::occt
