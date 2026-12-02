#pragma once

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
     * @brief Writes every shape, each at its transform, to one STL file.
     *
     * Mesh shapes are written as they are; shapes without a mesh (results of
     * B-Rep operations) are meshed first, on a deep copy, so the given shapes
     * (shared with other threads) are never changed.
     *
     * @return false if shapes is empty, the file could not be written, or
     * progress was cancelled. The file may then be left partly written: the
     * caller removes it.
     */
    [[nodiscard]] bool writeSTL(const std::vector<PlacedShape>& shapes,
                                const std::filesystem::path&    path,
                                const ProgressRange&            progress = ProgressRange());
} // namespace geometry::occt
