#pragma once

#include "geometry/occt/parallel_for.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/section/footprint.hpp"
#include "geometry/section/placement.hpp"

namespace geometry::occt
{
    /** @brief What a shape's mesh covers of the ground once placed, on a grid of at most `cells` a side. Empty without a mesh. */
    [[nodiscard]] section::Footprint footprintOf(const Shape& shape, const section::Placement& placement, std::size_t cells = 96, const ParallelFor& parallelFor = {});
} // namespace geometry::occt
