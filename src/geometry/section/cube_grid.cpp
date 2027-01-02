#include "geometry/section/cube_grid.hpp"

#include "geometry/section/cube_element.hpp"

#include <algorithm>

namespace geometry::section
{
    CubeGrid CubeGrid::of(const Cell& size, std::span<const char> isKept)
    {
        CubeGrid grid;
        grid.size = size;
        grid.cubeIn.assign(isKept.size(), kNone);
        grid.nodeIn.assign((static_cast<std::size_t>(size[0]) + 1) * (static_cast<std::size_t>(size[1]) + 1) * (static_cast<std::size_t>(size[2]) + 1), kNone);
        const Cell        ends{size[0] + 1, size[1] + 1, size[2] + 1};
        const auto        along = static_cast<std::size_t>(std::ranges::max_element(size) - size.begin());
        const std::size_t u     = (along + 1) % 3;
        const std::size_t v     = (along + 2) % 3;
        const auto        add   = [&](const Cell& c) {
            auto& nodes = grid.corners.emplace_back();
            for (std::size_t corner = 0; corner < 8; ++corner)
            {
                const auto off  = cornerOf(corner);
                const Cell at   = {c[0] + off[0], c[1] + off[1], c[2] + off[2]};
                auto&      node = grid.nodeIn[place(at, ends)];
                if (node == kNone)
                {
                    node = static_cast<std::uint32_t>(grid.nodes.size());
                    grid.nodes.push_back(at);
                }
                nodes[corner] = node;
            }
            grid.cubeIn[place(c, size)] = static_cast<std::uint32_t>(grid.cubes.size());
            grid.cubes.push_back(c);
        };
        Cell c{};
        for (c[along] = 0; c[along] < size[along]; ++c[along])
        {
            grid.slabs.push_back(static_cast<std::uint32_t>(grid.cubes.size()));
            for (c[v] = 0; c[v] < size[v]; ++c[v])
                for (c[u] = 0; c[u] < size[u]; ++c[u])
                    if (isKept[place(c, size)] != 0)
                        add(c);
        }
        grid.slabs.push_back(static_cast<std::uint32_t>(grid.cubes.size()));
        return grid;
    }

    CubeGrid CubeGrid::coarser() const
    {
        const Cell        half{(size[0] + 1) / 2, (size[1] + 1) / 2, (size[2] + 1) / 2};
        std::vector<char> isKept(static_cast<std::size_t>(half[0]) * static_cast<std::size_t>(half[1]) * static_cast<std::size_t>(half[2]), 0);
        for (const Cell& c : cubes)
            isKept[place({c[0] / 2, c[1] / 2, c[2] / 2}, half)] = 1;
        return of(half, isKept);
    }
} // namespace geometry::section
