#pragma once

#include "geometry/occt/windows_prelude.hpp"
// clang-format off: keep the prelude first
#include "geometry/occt/parallel_for.hpp"
// clang-format on

#include <Message_ProgressRange.hxx>
#include <Poly_Triangulation.hxx>
#include <filesystem>

namespace geometry::occt
{
    /**
     * @brief Whether path is a single-block binary STL: exactly 84 bytes of
     * header and count, then 50 bytes per triangle the count announces.
     * Anything else (ASCII, several solids, trailing bytes) is left to RWStl.
     */
    [[nodiscard]] bool isBinarySTL(const std::filesystem::path& path);

    /**
     * @brief Reads a binary STL (see isBinarySTL()) into a triangulation,
     * the work spread with parallelFor. Its nodes are stored as float, or as
     * double when doublePrecision is set (filled directly: no second,
     * single-threaded copy).
     *
     * The result is RWStl::ReadFile's, node for node: vertices with the same
     * coordinates (bit for bit) become one node, numbered in order of first
     * appearance; triangles left with two equal nodes are dropped; the
     * normals stored in the file are ignored.
     *
     * @throws std::runtime_error if the file can't be mapped, is not a
     * single-block binary STL, holds no triangle, or the read is cancelled
     * (user break on progress, checked between phases).
     */
    [[nodiscard]] occ::handle<Poly_Triangulation> readBinarySTL(const std::filesystem::path& path,
                                                                const Message_ProgressRange& progress        = Message_ProgressRange(),
                                                                const ParallelFor&           parallelFor     = {},
                                                                bool                         doublePrecision = false);
} // namespace geometry::occt
