#pragma once

#include "geometry/slicing/region.hpp"
#include "geometry/slicing/toolpaths.hpp"

#include <cstddef>
#include <vector>

namespace geometry::slicing
{
    /** @brief What the sparse inside of a layer looks like. */
    struct Infill
    {
        Pattern     pattern = Pattern::Lines;
        double      share   = 0.2;  ///< of it that is plastic, over 0
        double      width   = 0.45; ///< of a line, mm
        std::size_t layer   = 0;    ///< its number: some patterns change from one to the next
        double      height  = 0.0;  ///< where it is, mm: others change with that
    };

    /**
     * @brief The lines that fill a region sparsely.
     *
     * Whatever the region, lines are at places that only depend on the pattern,
     * so each layer stands on the one before. Concentric ones follow its edge.
     */
    [[nodiscard]] std::vector<ToolPath> infillIn(const Region& region, const Infill& infill);
} // namespace geometry::slicing
