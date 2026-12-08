#pragma once

#include "geometry/occt/parallel_for.hpp"
#include "geometry/occt/progress.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/occt/transform.hpp"

#include <filesystem>
#include <vector>

namespace geometry::occt
{
    /** @brief A shape and where it is placed. The shape must outlive the call it is passed to. */
    struct PlacedShape
    {
        const Shape* shape = nullptr;
        Transform    transform;
    };

    /**
     * @brief Writes every shape, each at its transform, to one binary STL file.
     *
     * Mesh shapes are written as they are; shapes without a mesh (results of
     * B-Rep operations) are meshed first (in parallel), on a deep copy, so
     * the given shapes (shared with other threads) are never changed.
     *
     * The triangles are placed and encoded in blocks, each block spread with
     * parallelFor, and written in order: the file is the same whatever the
     * number of threads. Each facet's normal is computed from its placed
     * corners (zero for a degenerate triangle); the attribute word is 0.
     *
     * @return false if shapes is empty or holds no triangle, there are more
     * triangles than binary STL can count (2^32 - 1), the file could not be
     * written, or progress was cancelled. The file may then be left partly
     * written: the caller removes it.
     */
    [[nodiscard]] bool writeSTL(const std::vector<PlacedShape>& shapes,
                                const std::filesystem::path&    path,
                                const ProgressRange&            progress    = ProgressRange(),
                                const ParallelFor&              parallelFor = {});
} // namespace geometry::occt
