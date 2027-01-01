#include "geometry/section/watcher.hpp"

#include "geometry/section/mesh.hpp"

#include <algorithm>
#include <utility>

namespace geometry::section
{
    std::vector<Segment> outlineOf(const Mesh& half, std::int32_t cut)
    {
        // Those of one triangle only: an edge between two of the cut's faces is there both ways.
        using Edge = std::pair<std::uint32_t, std::uint32_t>;
        std::vector<Edge> edges;
        for (const auto& triangle : half.triangles)
            if (triangle.cut == cut)
                for (std::size_t i = 0; i < 3; ++i)
                    edges.emplace_back(triangle.v.at(i), triangle.v.at((i + 1) % 3));
        std::ranges::sort(edges);
        std::vector<Segment> outline;
        for (const auto& [from, to] : edges)
            if (!std::ranges::binary_search(edges, Edge(to, from)))
                outline.push_back({half.vertices[from], half.vertices[to]});
        return outline;
    }
} // namespace geometry::section
