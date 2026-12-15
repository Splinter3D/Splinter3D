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
     * @brief Splits `shape` into its separate solids, one Shape each.
     *
     * Needed after a boolean split: BRepAlgoAPI_Splitter (see splitOnGrid())
     * returns every result piece still joined in one shape. Two solids that
     * merely touch (e.g. two neighboring cells of a grid split) commonly
     * share an edge or a vertex at their boundary, so face/edge adjacency
     * cannot tell them apart from a single piece cut in two - only the solid
     * boundary itself can, which `shape` must already have (see
     * sewToSolid() to build one out of a mesh's faces first).
     *
     * @param shape A shape made of one or more TopAbs_SOLID (see
     * sewToSolid(); splitOnGrid() preserves them through a split).
     * @return One Shape per solid, in no particular order.
     * @throws std::invalid_argument if `shape` is null or has no solid.
     */
    [[nodiscard]] std::vector<Shape> connectedPieces(const Shape& shape);
} // namespace geometry::occt
