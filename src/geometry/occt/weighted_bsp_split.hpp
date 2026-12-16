#pragma once

// Must come before any OCCT header (see the file).
#include "geometry/occt/windows_prelude.hpp"
// clang-format off: keep the prelude first
#include "geometry/occt/shape.hpp"
// clang-format on

#include <vector>

namespace geometry::occt
{
    /**
     * @brief Like scoredBspSplit(), except each candidate cut is scored on
     * BOTH how many final pieces it eventually leads to and volume
     * utilization, combined as
     *   pieceCountWeight * totalPieces - utilizationWeight * utilization
     * (lower is better). `pieceCountWeight`/`utilizationWeight` default to
     * the report's own section 1.5 weights for these two terms (1 and
     * 0.05) - piece count dominates unless two candidates tie on it.
     *
     * This exists to fix a real blind spot scored_bsp_split_test.cpp's own
     * comparison test demonstrates: scoring by utilization alone can trade
     * many extra pieces for a marginal packing gain. "How many final
     * pieces a candidate leads to" is estimated by completing each
     * candidate's two halves with scoredBspSplit() itself - one greedy,
     * non-branching pass, not by trying every future candidate too (an
     * earlier version did exactly that; it was exponential in depth and
     * never finished, not even on the 1mm STL cube fixture - see
     * CUTTING_NOTES.txt). Only the winning candidate at each step is
     * actually committed to and recursed into for real; every other
     * candidate's estimate is discarded once it has served to rank it.
     * Still not the report's real beam search (see scored_bsp_split.hpp's
     * header for the full list of what that needs beyond this).
     *
     * Cuts through geometry::manifold::splitByPlane()/decompose(), not
     * BRepAlgoAPI_Splitter - OCCT's own booleans confirmed too slow to
     * evaluate real candidate counts at a realistic part scale (see
     * CUTTING_NOTES.txt's "checking at real scale" section). This changed
     * the precondition below from an OCCT solid (sewToSolid()) to a plain
     * mesh shape.
     *
     * @param shape A mesh shape (see Shape::mesh()) that is already a
     * valid, closed, manifold triangle mesh - checked lazily the first time
     * a piece actually needs cutting, not up front; a shape that already
     * fits is never checked at all.
     * @param step How far apart, along each axis, the candidate planes are
     * (mm); see candidatePlanes().
     * @param pieceCountWeight How much one more final piece costs.
     * @param utilizationWeight How much one unit of volume utilization is
     * worth (utilization is in [0, 1], so this is usually much smaller
     * than `pieceCountWeight` to matter only as a tie-breaker).
     * @param maxDepth Same safety net as greedyBspSplit(): how many cuts
     * deep a single branch may go before this gives up on it.
     * @return Every final piece, each already fitting the build volume.
     * @throws std::invalid_argument if `shape` is not a mesh shape, or
     * `maxX`, `maxY`, `maxZ` or `step` is not strictly positive.
     * @throws std::runtime_error if no candidate at the root could be
     * completed (every branch either failed to separate or exceeded
     * `maxDepth` somewhere down the line).
     */
    [[nodiscard]] std::vector<Shape> weightedBspSplit(const Shape& shape, double maxX, double maxY, double maxZ,
                                                      double step, double pieceCountWeight = 1.0,
                                                      double utilizationWeight = 0.05, int maxDepth = 64);
} // namespace geometry::occt
