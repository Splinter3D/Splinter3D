#pragma once

#include "geometry/section/monitor.hpp"
#include "geometry/section/voxels.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace geometry::section
{
    /**
     * @brief Some of the cubes of a grid, and their corners, both numbered.
     *
     * Cubes are numbered slab after slab, across the axis the grid is longest
     * along. Every other slab shares no corner: threads can each take one, and
     * add to what its corners bear without waiting for the others.
     */
    struct CubeGrid
    {
        using Cell = Voxels::Cell;

        static constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

        Cell                                      size{};  // cubes along each axis
        std::vector<Cell>                         cubes;   // where each is
        std::vector<Cell>                         nodes;   // the corner of the grid each is on
        std::vector<std::array<std::uint32_t, 8>> corners; // the nodes of each cube (see cornerOf())
        std::vector<std::uint32_t>                slabs;   // the first cube of each, then how many there are
        std::vector<std::uint32_t>                cubeIn;  // per place for a cube, x fastest: its number, or kNone
        std::vector<std::uint32_t>                nodeIn;  // per corner of the grid, likewise

        /** @param isKept For each place for a cube, x fastest, whether there is one. */
        [[nodiscard]] static CubeGrid of(const Cell& size, std::span<const char> isKept);

        /** @brief That of cubes twice as large, where there is at least one of these. */
        [[nodiscard]] CubeGrid coarser() const;

        /** @brief The number of the cube there, or kNone. */
        [[nodiscard]] std::uint32_t cubeAt(const Cell& c) const noexcept
        {
            const bool isIn = c[0] >= 0 && c[1] >= 0 && c[2] >= 0 && c[0] < size[0] && c[1] < size[1] && c[2] < size[2];
            return isIn && !cubeIn.empty() ? cubeIn[place(c, size)] : kNone;
        }

        /** @brief The number of the node there, or kNone. */
        [[nodiscard]] std::uint32_t nodeAt(const Cell& c) const noexcept
        {
            const bool isIn = c[0] >= 0 && c[1] >= 0 && c[2] >= 0 && c[0] <= size[0] && c[1] <= size[1] && c[2] <= size[2];
            return isIn && !nodeIn.empty() ? nodeIn[place(c, {size[0] + 1, size[1] + 1, size[2] + 1})] : kNone;
        }

        /** @brief body(first, last) for a slab of cubes at a time, several at once: none of these shares a corner. */
        template <typename Body>
        void forSlabs(const Monitor& monitor, const Body& body) const
        {
            constexpr std::size_t kFew = 1500; // cubes: not worth several threads
            if (cubes.size() < kFew)
            {
                body(std::size_t{0}, cubes.size());
                return;
            }
            const std::size_t count = slabs.size() - 1;
            for (const std::size_t first : {std::size_t{0}, std::size_t{1}})
                monitor.forEach((count + 1 - first) / 2, [&](std::size_t i) { body(static_cast<std::size_t>(slabs[first + 2 * i]), static_cast<std::size_t>(slabs[first + 2 * i + 1])); });
        }

      private:
        [[nodiscard]] static std::size_t place(const Cell& c, const Cell& size) noexcept
        {
            return (static_cast<std::size_t>(c[2]) * static_cast<std::size_t>(size[1]) + static_cast<std::size_t>(c[1])) * static_cast<std::size_t>(size[0]) +
                   static_cast<std::size_t>(c[0]);
        }
    };
} // namespace geometry::section
