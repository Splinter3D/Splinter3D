#pragma once

#include "geometry/occt/mesh_pick_index.hpp"
#include "geometry/occt/parallel_for.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/section/math.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace geometry::paint
{
    /// What surfaceAround() takes for an edge, degrees: less is a curve drawn with triangles.
    inline constexpr double kEdgeAngle = 30.0;

    /**
     * @brief The triangles of a mesh one gets to from one of them without
     * going over an edge, where the surface turns by more than that angle;
     * that one included.
     */
    [[nodiscard]] std::vector<std::uint32_t> surfaceAround(const occt::Shape& shape, std::uint32_t triangle, double edgeAngle = kEdgeAngle,
                                                           const occt::ParallelFor& parallelFor = {});

    /// What nearestTriangles() gives for a triangle of none.
    inline constexpr std::uint32_t kNowhere = 0xffff'ffffU;

    /** @brief A triangle as nearestTriangles() looks for it: its middle, and which way it faces. */
    struct Spot
    {
        section::Vec3 at;
        section::Vec3 normal;
    };

    /**
     * @brief For each of `count` triangles made from another mesh, the one of
     * that mesh it lies on, or kNowhere if there is none within `within`.
     *
     * @param spot Where each is, on that mesh; an empty normal for those that are not of it.
     */
    [[nodiscard]] std::vector<std::uint32_t> nearestTriangles(const occt::MeshPickIndex& index, std::size_t count, const std::function<Spot(std::size_t)>& spot, double within,
                                                              const occt::ParallelFor& parallelFor = {});
} // namespace geometry::paint
