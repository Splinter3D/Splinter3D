#pragma once

#include "geometry/section/math.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

/**
 * @file toolpaths.hpp
 * @brief From meshes to the lines a printer draws, layer by layer (see docs/PRINTING.md).
 */

namespace geometry::slicing
{
    /** @brief What a line is part of, in the order they are printed. */
    enum class Kind : std::uint8_t
    {
        Skirt,
        Brim,
        Support,
        InnerWall,
        OuterWall,
        Bridge, ///< over nothing
        Solid,
        Infill,
    };

    /** @brief What the sparse inside looks like from above. */
    enum class Pattern : std::uint8_t
    {
        Lines, ///< one way on a layer, across it on the next
        Grid,
        Triangles,
        Cubic, ///< cubes that stand on a corner
        Honeycomb,
        Gyroid, ///< waves that lean one way, then the other
        Concentric,
    };

    /// Lines around several models are of none.
    inline constexpr std::size_t kNoModel = std::numeric_limits<std::size_t>::max();

    struct ToolPath
    {
        std::vector<section::Vec2> points; ///< mm; the first is not repeated at the end of a closed one
        Kind                       kind     = Kind::Infill;
        bool                       isClosed = false;
        double                     width    = 0.0;      ///< of plastic, mm: with the height of the layer and the length, its volume
        std::size_t                model    = kNoModel; ///< the one it is printed for: its place among the meshes
    };

    struct Layer
    {
        double                top = 0.0;  ///< where the nozzle is, mm
        std::vector<ToolPath> paths;      ///< in the order to print them
        double                area = 0.0; ///< of the models there, mm2
        double                lost = 0.0; ///< of it, what is thinner than a line: not printed
    };

    struct SliceOptions
    {
        double  layer    = 0.2;  ///< mm
        double  line     = 0.45; ///< how far lines are from each other, mm
        int     walls    = 3;
        double  infill   = 0.2; ///< share of the inside that is plastic
        double  shell    = 0.8; ///< how thick what closes the top and the bottom is, mm
        bool    supports = false;
        double  brim     = 0.0;            ///< mm; without one, a line goes around everything first, for the plastic to flow
        Pattern pattern  = Pattern::Lines; ///< of the inside
    };

    /**
     * @brief What to print, for meshes that stand on Z = 0 where they are on the bed.
     * @throws section::Cancelled if the monitor says to stop.
     */
    [[nodiscard]] std::vector<Layer> toolPaths(std::span<const section::Mesh> meshes, const SliceOptions& options, const section::Monitor& monitor);
} // namespace geometry::slicing
