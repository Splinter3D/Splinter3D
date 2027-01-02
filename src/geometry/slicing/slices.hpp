#pragma once

#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"
#include "geometry/slicing/region.hpp"

#include <span>
#include <vector>

namespace geometry::slicing
{
    /**
     * @brief What each layer of meshes that stand on Z = 0 covers, cut halfway up the layer.
     *
     * Meshes that go through each other are one. Where a surface has a hole, its
     * outline is closed with a straight line.
     *
     * @param layer The height of each, mm.
     */
    [[nodiscard]] std::vector<Region> slicesOf(std::span<const section::Mesh> meshes, double layer, const section::Monitor& monitor);
} // namespace geometry::slicing
