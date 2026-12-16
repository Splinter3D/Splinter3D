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
     * @brief The report's section 1.5 beam search, finally at its own beam
     * width (`beamWidth`, defaulting to the report's b=4): at each step,
     * every partial solution currently kept cuts its own single largest
     * still-oversized piece by every candidate plane (see
     * candidatePlanes()), every resulting partial solution is scored the
     * same way weightedBspSplit() scores a whole result
     * (pieceCountWeight * totalPieces - utilizationWeight * utilization,
     * over every piece the partial solution holds so far, finished or
     * not), near-duplicates (see below) are dropped, and only the best
     * `beamWidth` survive into the next step. This repeats until every
     * surviving partial solution is fully cut, then the best complete one
     * is returned.
     *
     * Unlike weightedBspSplit(), no per-candidate lookahead simulation is
     * needed here: the beam's own breadth over real iterations - several
     * genuinely different partial solutions compared against each other
     * once they are each a little further along - replaces it, and is
     * what weightedBspSplit's own one-shot greedy estimate (see its
     * header) could not give without exploding in cost. That also makes
     * this cheaper per candidate than weightedBspSplit(), not more
     * expensive, for the same reason: beamWidth x candidates per step,
     * not candidates x (cost of a full greedy completion).
     *
     * "Near-duplicate" here is a simplification of the report's own
     * unspecified criterion: two partial solutions with the same piece
     * count whose piece volumes match pairwise (sorted) within 1% are
     * treated as the same and only the better-scoring one is kept. The
     * report compares full trees some other way it does not detail; this
     * is cheap and good enough to stop the beam filling up with many
     * near-identical cuts of the same piece, not a faithful reproduction
     * of whatever Chopper actually does.
     *
     * Also worth knowing: a partial solution's score only reflects the
     * pieces it holds so far. A solution with one large piece left to cut
     * can look cheaper (fewer pieces, counted now) than one that already
     * finished cutting that same region into several smaller pieces, even
     * though the first one is guaranteed to need at least one more piece
     * once it too is finished. This is the same approximation the
     * technique itself relies on, not a bug particular to this
     * implementation.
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
     * @param beamWidth How many partial solutions are kept between steps.
     * @param pieceCountWeight How much one more final piece costs.
     * @param utilizationWeight How much one unit of volume utilization is
     * worth (see weightedBspSplit()'s own parameter of the same name).
     * @param maxIterations Safety net: how many times the whole beam may
     * be advanced before this gives up, not a tuning knob for normal use.
     * @return Every piece of the best fully-cut partial solution found.
     * @throws std::invalid_argument if `shape` is not a mesh shape,
     * `beamWidth` is not strictly positive, or `maxX`, `maxY`, `maxZ` or
     * `step` is not strictly positive.
     * @throws std::runtime_error if the beam could not be advanced at all
     * on some iteration (every candidate on every still-oversized piece in
     * it failed), or if no partial solution finished within
     * `maxIterations`.
     */
    [[nodiscard]] std::vector<Shape> beamSearchSplit(const Shape& shape, double maxX, double maxY, double maxZ,
                                                     double step, int beamWidth = 4, double pieceCountWeight = 1.0,
                                                     double utilizationWeight = 0.05, int maxIterations = 256);
} // namespace geometry::occt
