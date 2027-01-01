#pragma once

#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace geometry::section
{
    /** @brief A box divided in cubes, and how much of each is solid. */
    struct Voxels
    {
        using Cell = std::array<std::int32_t, 3>; // along X, Y, Z

        Vec3               origin;     // lowest corner of cell (0, 0, 0)
        double             cell = 1.0; // side, mm
        Cell               size{};
        std::vector<float> filled; // share of each that is solid, [0, 1]

        /** @brief Empty cubes over a box, their middle the box's. */
        [[nodiscard]] static Voxels covering(const Box3& box, double cell);

        [[nodiscard]] std::size_t count() const noexcept
        {
            return static_cast<std::size_t>(size[0]) * static_cast<std::size_t>(size[1]) * static_cast<std::size_t>(size[2]);
        }

        [[nodiscard]] std::size_t index(const Cell& c) const noexcept
        {
            return (static_cast<std::size_t>(c[2]) * static_cast<std::size_t>(size[1]) + static_cast<std::size_t>(c[1])) * static_cast<std::size_t>(size[0]) +
                   static_cast<std::size_t>(c[0]);
        }

        [[nodiscard]] Cell cellAt(std::size_t number) const noexcept;

        [[nodiscard]] bool contains(const Cell& c) const noexcept
        {
            return c[0] >= 0 && c[1] >= 0 && c[2] >= 0 && c[0] < size[0] && c[1] < size[1] && c[2] < size[2];
        }

        /** @brief The empty cells of this grid over a box, as a grid of their own; `first` is told where it starts. */
        [[nodiscard]] Voxels over(const Box3& box, Cell& first) const;

        /**
         * @brief Adds what a mesh fills of each cube.
         *
         * Nine lines go up through each column; what is between where one
         * enters the mesh and where it leaves it is solid. Overlapping solids
         * count once, and gaps in the surface only spoil the lines that go
         * through them.
         */
        void add(const Mesh& mesh, const Monitor& monitor);

        /** @brief How full each third of a cube is, along each axis: x goes fastest, then y. */
        using Thirds = std::array<float, 27>;

        /**
         * @brief What a mesh fills of some of the cubes, third by third:
         * `numbers` has the place of each cube among the `cubes` asked for, or
         * a larger number. Lines go through along each axis here, for sides
         * across any of them to be where they are.
         */
        [[nodiscard]] std::vector<Thirds> thirdsOf(const Mesh& mesh, std::span<const std::uint32_t> numbers, std::size_t cubes, const Monitor& monitor) const;
    };
} // namespace geometry::section
