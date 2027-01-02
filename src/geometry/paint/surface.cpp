#include "surface.hpp"

#include <Poly_Triangulation.hxx>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <gp_Pnt.hxx>
#include <numbers>
#include <utility>

namespace geometry::paint
{
    namespace
    {
        using section::Vec3;
        using Nodes = std::array<std::uint32_t, 3>;

        constexpr std::size_t kChunk = std::size_t{1} << 14U;

        template <typename Body>
        void forEach(const occt::ParallelFor& parallelFor, std::size_t count, const Body& body)
        {
            occt::runParallel(parallelFor, 0, (count + kChunk - 1) / kChunk, [&](std::size_t chunk) {
                for (std::size_t i = chunk * kChunk; i < std::min(count, (chunk + 1) * kChunk); ++i)
                    body(i);
            });
        }

        Nodes nodesOf(const Poly_Triangulation& mesh, std::size_t triangle)
        {
            int a = 0;
            int b = 0;
            int c = 0;
            mesh.Triangle(static_cast<int>(triangle) + 1).Get(a, b, c);
            return {static_cast<std::uint32_t>(a - 1), static_cast<std::uint32_t>(b - 1), static_cast<std::uint32_t>(c - 1)};
        }

        // The triangles around each node, one after the other.
        struct Around
        {
            std::vector<std::uint32_t> first; // where those of a node start; one more at the end
            std::vector<std::uint32_t> triangles;
        };

        Around aroundNodes(const Poly_Triangulation& mesh, const occt::ParallelFor& parallelFor)
        {
            const auto nodes     = static_cast<std::size_t>(mesh.NbNodes());
            const auto triangles = static_cast<std::size_t>(mesh.NbTriangles());
            Around     around;
            around.first.resize(nodes + 1);
            forEach(parallelFor, triangles, [&](std::size_t t) {
                for (const auto node : nodesOf(mesh, t))
                    std::atomic_ref(around.first[node + 1]).fetch_add(1, std::memory_order_relaxed);
            });
            for (std::size_t node = 0; node < nodes; ++node)
                around.first[node + 1] += around.first[node];
            around.triangles.resize(3 * triangles);
            std::vector<std::uint32_t> next(around.first.begin(), around.first.end() - 1);
            forEach(parallelFor, triangles, [&](std::size_t t) {
                for (const auto node : nodesOf(mesh, t))
                    around.triangles[std::atomic_ref(next[node]).fetch_add(1, std::memory_order_relaxed)] = static_cast<std::uint32_t>(t);
            });
            return around;
        }

        Vec3 normalOf(const Poly_Triangulation& mesh, const Nodes& nodes)
        {
            const auto at = [&](std::uint32_t node) {
                const gp_Pnt point = mesh.Node(static_cast<int>(node) + 1);
                return Vec3{point.X(), point.Y(), point.Z()};
            };
            const Vec3 a = at(nodes[0]);
            return normalized(cross(at(nodes[1]) - a, at(nodes[2]) - a));
        }
    } // namespace

    std::vector<std::uint32_t> surfaceAround(const occt::Shape& shape, std::uint32_t triangle, double edgeAngle, const occt::ParallelFor& parallelFor)
    {
        const auto   mesh   = shape.mesh();
        const Around around = aroundNodes(*mesh, parallelFor);
        const double least  = std::cos(edgeAngle * std::numbers::pi / 180.0);

        std::vector<char>          isIn(static_cast<std::size_t>(mesh->NbTriangles()));
        std::vector<std::uint32_t> surface{triangle};
        isIn[triangle] = 1;
        for (std::size_t i = 0; i < surface.size(); ++i)
        {
            const Nodes nodes  = nodesOf(*mesh, surface[i]);
            const Vec3  normal = normalOf(*mesh, nodes);
            for (std::size_t side = 0; side < 3; ++side)
            {
                const auto a = nodes[side];
                const auto b = nodes[(side + 1) % 3];
                for (std::uint32_t at = around.first[a]; at < around.first[a + 1]; ++at)
                {
                    const std::uint32_t other = around.triangles[at];
                    if (isIn[other] != 0)
                        continue;
                    const Nodes of = nodesOf(*mesh, other);
                    if (std::ranges::find(of, b) == of.end())
                        continue;
                    // One without an area faces nowhere: it is no edge.
                    const Vec3 facing = normalOf(*mesh, of);
                    if (dot(facing, facing) > 0.0 && dot(normal, normal) > 0.0 && dot(facing, normal) < least)
                        continue;
                    isIn[other] = 1;
                    surface.push_back(other);
                }
            }
        }
        return surface;
    }

    std::vector<std::uint32_t> nearestTriangles(const occt::MeshPickIndex& index, std::size_t count, const std::function<Spot(std::size_t)>& spot, double within,
                                                const occt::ParallelFor& parallelFor)
    {
        std::vector<std::uint32_t> nearest(count, kNowhere);
        forEach(parallelFor, count, [&](std::size_t i) {
            const auto [at, normal] = spot(i);
            if (dot(normal, normal) > 0.0)
                nearest[i] = index.closest({at.x, at.y, at.z}, {normal.x, normal.y, normal.z}, within).value_or(kNowhere);
        });
        return nearest;
    }
} // namespace geometry::paint
