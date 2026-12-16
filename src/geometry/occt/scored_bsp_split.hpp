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
     * @brief Cuts `shape` until every piece fits inside maxX x maxY x maxZ
     * (mm), the same way greedyBspSplit() does, except each oversized
     * piece is cut by the best of several real candidate planes (see
     * candidatePlanes(), spaced `step` apart along the piece's own OBB
     * axes) instead of always bisecting the longest axis blindly. "Best"
     * is scored by volume utilization alone (enclosed volume over bounding
     * volume, summed across the resulting pieces) - the cheapest of the
     * report's section 1.5 objective terms to compute with what exists so
     * far.
     *
     * This is a first, deliberately small step towards that section's
     * actual beam search, not the thing itself. Still missing, in rough
     * order of how much more machinery each needs:
     *   - A beam of more than one candidate tree (b=4 in the report): this
     *     keeps only the single best cut at each step, i.e. beam width 1.
     *   - The 129 octahedron-subdivision normals as extra candidates,
     *     alongside the OBB axes used here.
     *   - Scoring on piece count, connector feasibility, fragility, joint
     *     discretion, symmetry and the FEM structural term - all either
     *     need a lookahead over the whole remaining tree (piece count) or
     *     components this project does not have yet (connectors, a
     *     fragility/FEM estimate).
     *   - Near-duplicate elimination between scored candidates.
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
     * (mm); smaller tries more candidates per cut (slower, usually a
     * better choice) at a cost closer to the report's own 0.5 cm.
     * @param maxDepth Same safety net as greedyBspSplit(): how many cuts a
     * single piece may need before this gives up.
     * @return Every final piece, each already fitting the build volume.
     * @throws std::invalid_argument if `shape` is not a mesh shape, or
     * `maxX`, `maxY`, `maxZ` or `step` is not strictly positive.
     * @throws std::runtime_error if a piece still does not fit after
     * `maxDepth` cuts, or if every candidate cut failed or left the piece
     * unseparated for an oversized piece (`step` too coarse for its size).
     */
    [[nodiscard]] std::vector<Shape> scoredBspSplit(const Shape& shape, double maxX, double maxY, double maxZ,
                                                    double step, int maxDepth = 64);
} // namespace geometry::occt
