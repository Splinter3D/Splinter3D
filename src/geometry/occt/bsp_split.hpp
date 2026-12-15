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
     * @brief Recursively cuts `shape` until every resulting piece fits
     * inside maxX x maxY x maxZ (mm, see fitsBuildVolume()): the report's
     * greedy BSP baseline, the step before any beam search over candidate
     * planes. Each oversized piece is cut exactly once, through the
     * midpoint of its own longest OBB axis, and both halves are tested and
     * recut the same way - this converges (every cut at least halves the
     * longest dimension) but is not plane-count-optimal: a beam search
     * evaluating several candidate planes per cut, as the report's
     * reference algorithm (Chopper) does, can get away with fewer, better-
     * placed pieces. That refinement is not built yet.
     *
     * @param shape A closed solid (see sewToSolid(); a plain mesh shape, or
     * one with no solid at all, cannot be cut this way).
     * @param maxDepth How many cuts a single piece may need before this
     * gives up: a shape already smaller than the build volume on at least
     * two axes before the recursion starts needs very few; this is a safety
     * net against an input that can mathematically never converge (e.g. a
     * build volume with a non-positive dimension slipping past
     * construction), not a tuning knob for normal use.
     * @return Every final piece, each already fitting the build volume.
     * @throws std::invalid_argument if `shape` has no solid, or `maxX`,
     * `maxY` or `maxZ` is not strictly positive.
     * @throws std::runtime_error if a piece still does not fit after
     * `maxDepth` cuts.
     */
    [[nodiscard]] std::vector<Shape> greedyBspSplit(const Shape& shape, double maxX, double maxY, double maxZ,
                                                    int maxDepth = 64);
} // namespace geometry::occt
