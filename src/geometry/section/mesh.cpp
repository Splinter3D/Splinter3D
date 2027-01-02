#include "geometry/section/mesh.hpp"

#include "geometry/section/error.hpp"
#include "geometry/section/forest.hpp"
#include "geometry/section/numbered.hpp"
#include "geometry/section/parallel.hpp"

#include <Poly_Triangulation.hxx>
#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <gp_Pnt.hxx>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>

namespace geometry::section
{
    namespace
    {
        constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

        // The connected surfaces of a mesh.
        struct Surfaces
        {
            // The number of the surface each vertex is on, in the order of their
            // first vertex; kNone if no triangle uses it. Empty if there is only one.
            occt::UninitializedVector<std::uint32_t> ofVertex;
            std::uint32_t                            count = 0;

            [[nodiscard]] std::uint32_t of(std::size_t vertex) const
            {
                return ofVertex.empty() ? 0U : ofVertex[vertex];
            }

            [[nodiscard]] std::uint32_t of(const Triangle& t) const
            {
                return of(t.v[0]);
            }
        };

        Surfaces connectedSurfaces(const Mesh& mesh, const Monitor& monitor)
        {
            const std::size_t vertices = mesh.vertices.size();
            Forest            forest(vertices, monitor);
            forEachItem(monitor, mesh.triangles.size(), [&](std::size_t i) {
                const auto& v = mesh.triangles[i].v;
                forest.join(v[0], v[1]);
                forest.join(v[1], v[2]);
            });
            // Vertices no triangle uses are trees of their own.
            const auto roots = gather(
                monitor, vertices, std::vector<std::uint32_t>{},
                [&](std::vector<std::uint32_t>& found, std::size_t v) {
                    if (forest.root(static_cast<std::uint32_t>(v)) == v)
                        found.push_back(static_cast<std::uint32_t>(v));
                },
                [](std::vector<std::uint32_t>& all, const std::vector<std::uint32_t>& more) { all.insert(all.end(), more.begin(), more.end()); });
            Surfaces surfaces;
            surfaces.count = 1;
            if (roots.size() <= 1)
                return surfaces;

            const AtomicArray<std::uint8_t> used(monitor, vertices, [](std::size_t /*v*/) { return 0; });
            forEachItem(monitor, mesh.triangles.size(), [&](std::size_t i) {
                auto& flag = used[forest.root(mesh.triangles[i].v[0])];
                if (flag.load(std::memory_order_relaxed) == 0) // most are set already: don't fight over the cache line
                    flag.store(1, std::memory_order_relaxed);
            });
            surfaces.count = 0;
            std::unordered_map<std::uint32_t, std::uint32_t> number;
            for (const auto v : roots)
            {
                const bool isUsed = used[v].load(std::memory_order_relaxed) != 0;
                number.emplace(v, isUsed ? surfaces.count : kNone);
                if (isUsed)
                    ++surfaces.count;
            }
            surfaces.ofVertex.resize(vertices);
            forEachItem(monitor, vertices,
                        [&](std::size_t v) { surfaces.ofVertex[v] = number.find(forest.root(static_cast<std::uint32_t>(v)))->second; });
            return surfaces;
        }

        constexpr double      kSmallHole      = 2.0;  // mm across: about what a nozzle draws over
        constexpr double      kSmallHoleShare = 0.01; // of the model's size: a small model has small features
        constexpr std::size_t kMostSides      = 64;   // of a hole that is filled

        double sixVolumes(const std::array<Vec3, 3>& c, const Vec3& origin)
        {
            return dot(c[0] - origin, cross(c[1] - origin, c[2] - origin));
        }

        // Mixes a 64-bit value well enough that sums of it only cancel when the values do (splitmix64).
        constexpr std::uint64_t scramble(std::uint64_t x) noexcept
        {
            x += 0x9e3779b97f4a7c15ULL;
            x = (x ^ (x >> 30U)) * 0xbf58476d1ce4e5b9ULL;
            x = (x ^ (x >> 27U)) * 0x94d049bb133111ebULL;
            return x ^ (x >> 31U);
        }

        constexpr std::uint64_t edgeKey(std::uint32_t a, std::uint32_t b) noexcept
        {
            return (std::uint64_t{std::min(a, b)} << 32U) | std::max(a, b);
        }

        // An edge as a triangle goes along it.
        struct Edge
        {
            std::uint32_t from = 0;
            std::uint32_t to   = 0;

            // Opposite for the two ways along the same edge.
            [[nodiscard]] std::uint64_t signature() const noexcept
            {
                const std::uint64_t h = scramble(edgeKey(from, to));
                return from < to ? h : ~h + 1U;
            }
        };

        std::array<Edge, 3> edgesOf(const Triangle& t) noexcept
        {
            return {Edge{t.v[0], t.v[1]}, Edge{t.v[1], t.v[2]}, Edge{t.v[2], t.v[0]}};
        }

        // Those left once each edge is matched with an opposite one, sorted.
        std::vector<Edge> unmatched(std::vector<Edge> edges)
        {
            std::ranges::sort(edges, {}, [](const Edge& e) { return edgeKey(e.from, e.to); });
            std::vector<Edge> open;
            for (std::size_t i = 0; i < edges.size();)
            {
                const std::uint64_t key     = edgeKey(edges[i].from, edges[i].to);
                int                 balance = 0;
                for (; i < edges.size() && edgeKey(edges[i].from, edges[i].to) == key; ++i)
                    balance += edges[i].from < edges[i].to ? 1 : -1;
                const auto low  = static_cast<std::uint32_t>(key >> 32U);
                const auto high = static_cast<std::uint32_t>(key & 0xffffffffU);
                open.insert(open.end(), static_cast<std::size_t>(std::abs(balance)), balance > 0 ? Edge{low, high} : Edge{high, low});
            }
            return open;
        }

        // The edges with no matching neighbour. Around each vertex, the
        // signatures of its edges cancel when all are matched: only edges
        // between two vertices where they don't need a closer look, which on
        // a mesh of millions of triangles are few, or none.
        std::vector<Edge> openEdges(const Mesh& mesh, const Monitor& monitor)
        {
            const AtomicArray<std::uint64_t> around(monitor, mesh.vertices.size(), [](std::size_t /*v*/) { return 0; });
            forEachItem(monitor, mesh.triangles.size(), [&](std::size_t i) {
                for (const Edge& e : edgesOf(mesh.triangles[i]))
                {
                    const std::uint64_t signature = e.signature();
                    around[e.from].fetch_add(signature, std::memory_order_relaxed);
                    around[e.to].fetch_add(signature, std::memory_order_relaxed);
                }
            });
            const auto isOpen = [&](std::uint32_t v) {
                return around[v].load(std::memory_order_relaxed) != 0;
            };
            return unmatched(gather(
                monitor, mesh.triangles.size(), std::vector<Edge>{},
                [&](std::vector<Edge>& found, std::size_t i) {
                    std::ranges::copy_if(edgesOf(mesh.triangles[i]), std::back_inserter(found), [&](const Edge& e) { return isOpen(e.from) && isOpen(e.to); });
                },
                [](std::vector<Edge>& all, const std::vector<Edge>& more) { all.insert(all.end(), more.begin(), more.end()); }));
        }

        // What separate() knows about one connected surface.
        struct Surface
        {
            Box3          box;
            double        volume    = 0.0;
            std::int32_t  shell     = 0;
            std::uint32_t triangles = 0;
        };

        std::vector<Surface> describe(const Mesh& mesh, const Surfaces& surfaces, const Monitor& monitor)
        {
            constexpr std::uint32_t kFew   = 1024; // more would take each thread too long to put together
            const Vec3              origin = mesh.vertices.empty() ? Vec3{} : mesh.vertices.front();
            return gather(
                monitor, mesh.triangles.size(), std::vector<Surface>(surfaces.count),
                [&](std::vector<Surface>& all, std::size_t i) {
                    const Triangle& t = mesh.triangles[i];
                    Surface&        s = all[surfaces.of(t)];
                    const auto      c = mesh.corners(t);
                    for (const auto& p : c)
                        s.box.add(p);
                    s.volume += sixVolumes(c, origin) / 6.0;
                    s.shell = t.shell;
                    ++s.triangles;
                },
                [](std::vector<Surface>& all, const std::vector<Surface>& more) {
                    for (std::size_t s = 0; s < all.size(); ++s)
                        if (more[s].triangles > 0)
                        {
                            all[s].box.add(more[s].box);
                            all[s].volume += more[s].volume;
                            all[s].shell = more[s].shell;
                            all[s].triangles += more[s].triangles;
                        }
                },
                surfaces.count <= kFew ? Blocks::kMost : 1);
        }

        // Calls visit(i, j) once for each two surfaces whose boxes overlap: sorted along X, only close ones are compared.
        template <typename Visit>
        void forEachOverlap(const std::vector<Surface>& surfaces, const Visit& visit)
        {
            auto order = numbered<std::uint32_t>(surfaces.size());
            std::ranges::sort(order, {}, [&](std::uint32_t i) { return surfaces[i].box.min.x; });
            for (std::size_t a = 0; a < order.size(); ++a)
                for (std::size_t b = a + 1; b < order.size() && surfaces[order[b]].box.min.x <= surfaces[order[a]].box.max.x; ++b)
                    if (surfaces[order[a]].box.overlaps(surfaces[order[b]].box))
                        visit(order[a], order[b]);
        }

        // For each surface facing inwards (a cavity), the smallest solid whose box holds it; kNone for the others.
        std::vector<std::uint32_t> surroundings(const std::vector<Surface>& surfaces)
        {
            std::vector<std::uint32_t> around(surfaces.size(), kNone);
            const auto                 consider = [&](std::uint32_t cavity, std::uint32_t solid) {
                if (surfaces[cavity].volume < 0.0 && surfaces[solid].volume > 0.0 && surfaces[solid].box.contains(surfaces[cavity].box) &&
                    (around[cavity] == kNone || surfaces[solid].volume < surfaces[around[cavity]].volume))
                    around[cavity] = solid;
            };
            forEachOverlap(surfaces, [&](std::uint32_t i, std::uint32_t j) {
                consider(i, j);
                consider(j, i);
            });
            return around;
        }

        // Which solid each surface belongs to: cavities with what surrounds them, overlapping shells together.
        Forest groupSurfaces(const std::vector<Surface>& surfaces)
        {
            Forest groups(surfaces.size(), {});
            forEachOverlap(surfaces, [&](std::uint32_t i, std::uint32_t j) {
                if (surfaces[i].volume > 0.0 && surfaces[j].volume > 0.0 && surfaces[i].shell != surfaces[j].shell)
                    groups.join(i, j);
            });
            const auto around = surroundings(surfaces);
            for (std::uint32_t i = 0; i < around.size(); ++i)
                if (around[i] != kNone)
                    groups.join(i, around[i]);
            return groups;
        }

        // Makes a mesh of each group of vertices, no triangle joining two groups. Vertices of group kNoGroup are dropped.
        template <typename GroupOf>
        std::vector<Mesh> partition(const Mesh& mesh, std::size_t groups, const GroupOf& groupOf, const Monitor& monitor)
        {
            std::vector<Mesh>                        parts(groups);
            occt::UninitializedVector<std::uint32_t> renumbered(mesh.vertices.size());
            distribute(
                monitor, mesh.vertices.size(), groups, groupOf, [&](std::size_t g, std::size_t size) { parts[g].vertices.resize(size); },
                [&](std::size_t v, std::uint32_t g, std::uint32_t at) {
                    parts[g].vertices[at] = mesh.vertices[v];
                    renumbered[v]         = at;
                });
            distribute(
                monitor, mesh.triangles.size(), groups, [&](std::size_t i) { return groupOf(mesh.triangles[i].v[0]); },
                [&](std::size_t g, std::size_t size) { parts[g].triangles.resize(size); },
                [&](std::size_t i, std::uint32_t g, std::uint32_t at) {
                    parts[g].triangles[at] = relabeled(mesh.triangles[i], [&](std::uint32_t v) { return renumbered[v]; });
                });
            return parts;
        }
    } // namespace

    Mesh fromShape(const occt::Shape& shape, const Monitor& monitor)
    {
        const auto triangulation = shape.mesh();
        if (triangulation.IsNull())
            throw SectionError(Failure::NotAMesh, "Only a mesh can be sectioned");

        Mesh mesh;
        mesh.vertices.resize(static_cast<std::size_t>(triangulation->NbNodes()));
        mesh.triangles.resize(static_cast<std::size_t>(triangulation->NbTriangles()));
        forEachItem(monitor, mesh.vertices.size(), [&](std::size_t i) {
            const gp_Pnt p   = triangulation->Node(static_cast<int>(i) + 1);
            mesh.vertices[i] = {p.X(), p.Y(), p.Z()};
        });
        forEachItem(monitor, mesh.triangles.size(), [&](std::size_t i) {
            int a = 0;
            int b = 0;
            int c = 0;
            triangulation->Triangle(static_cast<int>(i) + 1).Get(a, b, c);
            Triangle t; // whole: what resize() left there is garbage
            t.v               = {static_cast<std::uint32_t>(a - 1), static_cast<std::uint32_t>(b - 1), static_cast<std::uint32_t>(c - 1)};
            mesh.triangles[i] = t;
        });
        return mesh;
    }

    occt::Shape toShape(const Mesh& mesh, occt::Shape::Precision precision, const Monitor& monitor)
    {
        const occ::handle<Poly_Triangulation> triangulation = new Poly_Triangulation();
        triangulation->SetDoublePrecision(precision == occt::Shape::Precision::Double);
        triangulation->ResizeNodes(static_cast<int>(mesh.vertices.size()), false);
        triangulation->ResizeTriangles(static_cast<int>(mesh.triangles.size()), false);
        forEachItem(monitor, mesh.vertices.size(), [&](std::size_t i) {
            triangulation->SetNode(static_cast<int>(i) + 1, gp_Pnt(mesh.vertices[i].x, mesh.vertices[i].y, mesh.vertices[i].z));
        });
        forEachItem(monitor, mesh.triangles.size(), [&](std::size_t i) {
            const auto& v = mesh.triangles[i].v;
            triangulation->SetTriangle(static_cast<int>(i) + 1, Poly_Triangle(static_cast<int>(v[0]) + 1, static_cast<int>(v[1]) + 1,
                                                                              static_cast<int>(v[2]) + 1));
        });
        return occt::Shape::fromMesh(triangulation);
    }

    Box3 bounds(const Mesh& mesh, const Monitor& monitor)
    {
        return gather(
            monitor, mesh.vertices.size(), Box3{}, [&](Box3& box, std::size_t i) { box.add(mesh.vertices[i]); },
            [](Box3& box, const Box3& other) { box.add(other); });
    }

    double volumeOf(const Mesh& mesh, const Monitor& monitor)
    {
        // From a point of the mesh rather than the origin: far from it, the terms would drown the result.
        const Vec3 origin = mesh.vertices.empty() ? Vec3{} : mesh.vertices.front();
        return gather(
                   monitor, mesh.triangles.size(), 0.0,
                   [&](double& sum, std::size_t i) { sum += sixVolumes(mesh.corners(mesh.triangles[i]), origin); },
                   [](double& sum, double other) { sum += other; }) /
               6.0;
    }

    Vec3 centroid(const Mesh& mesh, const Monitor& monitor)
    {
        struct Weighted
        {
            Vec3   sum;
            double volume = 0.0;
        };

        const Vec3     origin = mesh.vertices.empty() ? Vec3{} : mesh.vertices.front();
        const Weighted all    = gather(
            monitor, mesh.triangles.size(), Weighted{},
            [&](Weighted& w, std::size_t i) {
                const auto   c    = mesh.corners(mesh.triangles[i]);
                const double part = sixVolumes(c, origin);
                w.sum             = w.sum + ((c[0] - origin) + (c[1] - origin) + (c[2] - origin)) * (0.25 * part);
                w.volume += part;
            },
            [](Weighted& w, const Weighted& more) {
                w.sum = w.sum + more.sum;
                w.volume += more.volume;
            });
        return all.volume != 0.0 ? origin + all.sum * (1.0 / all.volume) : bounds(mesh, monitor).center();
    }

    bool isClosed(const Mesh& mesh, const Monitor& monitor)
    {
        // Each edge counts one way and its opposite the other: over a closed
        // surface they cancel. Scrambled, so different edges can't cancel
        // each other: one pass, without sorting the edges.
        const auto sum = gather(
            monitor, mesh.triangles.size(), std::uint64_t{0},
            [&](std::uint64_t& total, std::size_t i) {
                const auto edges = edgesOf(mesh.triangles[i]);
                total            = std::accumulate(edges.begin(), edges.end(), total, [](std::uint64_t before, const Edge& e) { return before + e.signature(); });
            },
            [](std::uint64_t& total, std::uint64_t other) { total += other; });
        return sum == 0 && !mesh.triangles.empty();
    }

    std::size_t openEdgeCount(const Mesh& mesh, const Monitor& monitor)
    {
        return openEdges(mesh, monitor).size();
    }

    std::vector<std::uint32_t> mergeNear(std::span<const Vec3> points, double tolerance)
    {
        // A grid of cells of that size: only the 27 cells around a point can hold one to merge it with.
        const auto cellOf = [tolerance](const Vec3& p) {
            return std::array<std::int64_t, 3>{static_cast<std::int64_t>(std::floor(p.x / tolerance)),
                                               static_cast<std::int64_t>(std::floor(p.y / tolerance)),
                                               static_cast<std::int64_t>(std::floor(p.z / tolerance))};
        };
        const auto keyOf = [](std::int64_t x, std::int64_t y, std::int64_t z) {
            return scramble(static_cast<std::uint64_t>(x) ^ scramble(static_cast<std::uint64_t>(y) ^ scramble(static_cast<std::uint64_t>(z))));
        };
        std::unordered_multimap<std::uint64_t, std::uint32_t> cells;
        cells.reserve(points.size());
        const auto findNear = [&](const Vec3& p) {
            const auto c = cellOf(p);
            for (std::int64_t dx = -1; dx <= 1; ++dx)
                for (std::int64_t dy = -1; dy <= 1; ++dy)
                    for (std::int64_t dz = -1; dz <= 1; ++dz)
                    {
                        const auto [first, last] = cells.equal_range(keyOf(c[0] + dx, c[1] + dy, c[2] + dz));
                        for (auto it = first; it != last; ++it)
                            if (length(points[it->second] - p) <= tolerance)
                                return it->second;
                    }
            return kNone;
        };
        std::vector<std::uint32_t> merged(points.size());
        for (std::uint32_t i = 0; i < merged.size(); ++i)
        {
            const std::uint32_t twin = findNear(points[i]);
            merged[i]                = twin == kNone ? i : twin;
            if (twin == kNone)
            {
                const auto c = cellOf(points[i]);
                cells.emplace(keyOf(c[0], c[1], c[2]), i);
            }
        }
        return merged;
    }

    void weld(Mesh& mesh, double tolerance)
    {
        if (tolerance <= 0.0)
            return;
        const auto merged = mergeNear(mesh.vertices, tolerance);
        std::ranges::transform(mesh.triangles, mesh.triangles.begin(), [&](const Triangle& t) { return relabeled(t, [&](std::uint32_t v) { return merged[v]; }); });
        std::erase_if(mesh.triangles, [](const Triangle& t) { return t.v[0] == t.v[1] || t.v[1] == t.v[2] || t.v[2] == t.v[0]; });
        compact(mesh);
    }

    std::size_t dropFlakes(Mesh& mesh, double thickness, const Monitor& monitor)
    {
        const auto               connected = connectedSurfaces(mesh, monitor);
        const auto               surfaces  = describe(mesh, connected, monitor);
        std::vector<char>        isFlake(surfaces.size(), 0);
        bool                     any    = false;
        std::size_t              solids = 0;
        std::vector<std::size_t> thin; // few, if any: their area is only worked out now
        for (std::size_t s = 0; s < surfaces.size(); ++s)
        {
            const Vec3 size = surfaces[s].box.size();
            if (std::abs(surfaces[s].volume) <= thickness * 2.0 * (size.x * size.y + size.y * size.z + size.z * size.x))
                thin.push_back(s);
            else if (surfaces[s].volume > 0.0)
                ++solids;
        }
        if (!thin.empty())
        {
            std::vector<double> area(surfaces.size(), 0.0);
            for (const Triangle& t : mesh.triangles)
                if (const auto c = mesh.corners(t); std::ranges::binary_search(thin, connected.of(t)))
                    area[connected.of(t)] += 0.5 * length(cross(c[1] - c[0], c[2] - c[0]));
            for (const auto s : thin)
            {
                isFlake[s] = std::abs(surfaces[s].volume) <= thickness * area[s] ? 1 : 0;
                any        = any || isFlake[s] != 0;
                if (isFlake[s] == 0 && surfaces[s].volume > 0.0)
                    ++solids;
            }
        }
        if (any)
        {
            std::erase_if(mesh.triangles, [&](const Triangle& t) { return isFlake[connected.of(t)] != 0; });
            compact(mesh, monitor);
        }
        return solids;
    }

    namespace
    {
        // Closes a polygon with the triangles of least area in all (Klincsek's algorithm).
        void fillPolygon(Mesh& mesh, std::span<const std::uint32_t> polygon)
        {
            const std::size_t        n = polygon.size();
            std::vector<double>      least(n * n, 0.0); // of the polygon from i to j
            std::vector<std::size_t> through(n * n, 0); // the third corner of the triangle on i and j
            const auto               at = [&](std::size_t i) -> const Vec3& { return mesh.vertices[polygon[i]]; };
            for (std::size_t span = 2; span < n; ++span)
                for (std::size_t i = 0; i + span < n; ++i)
                {
                    const std::size_t j = i + span;
                    least[i * n + j]    = std::numeric_limits<double>::infinity();
                    for (std::size_t k = i + 1; k < j; ++k)
                        if (const double area = least[i * n + k] + least[k * n + j] + length(cross(at(k) - at(i), at(j) - at(i))); area < least[i * n + j])
                        {
                            least[i * n + j]   = area;
                            through[i * n + j] = k;
                        }
                }
            std::vector<std::pair<std::size_t, std::size_t>> left{{0, n - 1}};
            while (!left.empty())
            {
                const auto [i, j] = left.back();
                left.pop_back();
                if (j < i + 2)
                    continue;
                const std::size_t k = through[i * n + j];
                mesh.triangles.push_back({{polygon[i], polygon[k], polygon[j]}, kModelSurface, 0});
                left.emplace_back(i, k);
                left.emplace_back(k, j);
            }
        }

        // Fills the holes no larger than that, given the edges around all of them. Returns how many of these edges it closed.
        std::size_t fillHoles(Mesh& mesh, std::span<const Edge> open, double largest)
        {
            std::vector<Edge> edges(open.begin(), open.end());
            std::ranges::sort(edges, {}, [](const Edge& e) { return std::pair{e.from, e.to}; });
            std::vector<char> used(edges.size(), 0);
            const auto        nextFrom = [&](std::uint32_t vertex) {
                for (auto e = std::ranges::lower_bound(edges, vertex, {}, &Edge::from); e != edges.end() && e->from == vertex; ++e)
                    if (const auto i = static_cast<std::size_t>(e - edges.begin()); used[i] == 0)
                        return i;
                return edges.size();
            };

            std::size_t                filled = 0;
            std::vector<std::uint32_t> path;
            for (std::size_t first = 0; first < edges.size(); ++first)
            {
                if (used[first] != 0)
                    continue;
                path.assign(1, edges[first].from);
                for (std::size_t e = nextFrom(path.back()); e < edges.size(); e = nextFrom(path.back()))
                {
                    used[e] = 1;
                    // Back to a vertex of the path: a hole. Those that share a vertex are told apart.
                    const auto start = std::ranges::find(path, edges[e].to);
                    if (start == path.end())
                    {
                        path.push_back(edges[e].to);
                        continue;
                    }
                    std::vector<std::uint32_t> hole(start, path.end());
                    path.erase(start + 1, path.end());
                    Box3 box;
                    for (const auto v : hole)
                        box.add(mesh.vertices[v]);
                    if (hole.size() < 3 || hole.size() > kMostSides || length(box.size()) > largest)
                        continue;
                    std::ranges::reverse(hole); // each edge the opposite way to that of the triangle on it
                    fillPolygon(mesh, hole);
                    filled += hole.size();
                }
            }
            return filled;
        }

        // What lies along the cracks of a mesh: the ends of its open edges.
        struct Rim
        {
            std::vector<std::uint32_t> vertices; // sorted
            std::vector<Vec3>          points;   // where each is
            std::vector<Edge>          edges;    // by number in `vertices`

            static Rim of(const Mesh& mesh, std::span<const Edge> open)
            {
                Rim rim;
                rim.vertices.reserve(open.size() * 2);
                for (const Edge& e : open)
                {
                    rim.vertices.push_back(e.from);
                    rim.vertices.push_back(e.to);
                }
                std::ranges::sort(rim.vertices);
                const auto repeated = std::ranges::unique(rim.vertices);
                rim.vertices.erase(repeated.begin(), repeated.end());
                rim.points.resize(rim.vertices.size());
                std::ranges::transform(rim.vertices, rim.points.begin(), [&](std::uint32_t v) { return mesh.vertices[v]; });
                const auto place = [&](std::uint32_t v) {
                    return static_cast<std::uint32_t>(std::ranges::lower_bound(rim.vertices, v) - rim.vertices.begin());
                };
                rim.edges.resize(open.size());
                std::ranges::transform(open, rim.edges.begin(), [&](const Edge& e) { return Edge{place(e.from), place(e.to)}; });
                return rim;
            }
        };

        struct Closed
        {
            std::vector<std::uint32_t> merged; // for each vertex of the rim, the one it becomes; empty if that closes nothing
            std::vector<Edge>          left;   // edges of the mesh still open
        };

        // Closes cracks by making vertices close to each other one. Only those along the cracks: details elsewhere, however small, are
        // none of our business.
        Closed closeCracks(const Rim& rim, double size, const Monitor& monitor)
        {
            std::vector<Edge>          open = rim.edges;
            std::vector<std::uint32_t> best;
            for (const double fraction : {1e-7, 1e-6, 1e-5, 1e-4})
            {
                monitor.check();
                auto              merged = mergeNear(rim.points, size * fraction);
                std::vector<Edge> left;
                for (const Edge& e : rim.edges)
                    if (merged[e.from] != merged[e.to]) // else its triangle collapses, and its two other edges match
                        left.push_back({merged[e.from], merged[e.to]});
                if (auto still = unmatched(std::move(left)); still.size() < open.size())
                {
                    open = std::move(still);
                    best = std::move(merged);
                }
                if (open.empty())
                    break;
            }
            std::ranges::transform(open, open.begin(), [&](const Edge& e) { return Edge{rim.vertices[e.from], rim.vertices[e.to]}; });
            return {std::move(best), std::move(open)};
        }

        // Makes each vertex the one given for it.
        void mergeVertices(Mesh& mesh, std::span<const std::uint32_t> become, const Monitor& monitor)
        {
            forEachItem(monitor, mesh.triangles.size(), [&](std::size_t i) {
                mesh.triangles[i] = relabeled(mesh.triangles[i], [&](std::uint32_t v) { return become[v]; });
            });
            std::erase_if(mesh.triangles, [](const Triangle& t) { return t.v[0] == t.v[1] || t.v[1] == t.v[2] || t.v[2] == t.v[0]; });
        }
    } // namespace

    bool repair(Mesh& mesh, const Monitor& monitor)
    {
        bool closed = isClosed(mesh, monitor);
        if (!closed)
        {
            const Rim    rim          = Rim::of(mesh, openEdges(mesh, monitor));
            const double size         = length(bounds(mesh, monitor).size());
            const auto [merged, left] = closeCracks(rim, size, monitor);
            if (!merged.empty())
            {
                auto become = numbered<std::uint32_t>(mesh.vertices.size());
                for (std::size_t i = 0; i < rim.vertices.size(); ++i)
                    become[rim.vertices[i]] = rim.vertices[merged[i]];
                mergeVertices(mesh, become, monitor);
            }
            const std::size_t filled = fillHoles(mesh, left, std::min(kSmallHole, kSmallHoleShare * size));
            closed                   = filled == left.size() && !mesh.triangles.empty();
        }
        compact(mesh, monitor);
        if (volumeOf(mesh, monitor) < 0.0)
            forEachItem(monitor, mesh.triangles.size(), [&](std::size_t i) { std::swap(mesh.triangles[i].v[1], mesh.triangles[i].v[2]); });
        return closed;
    }

    namespace
    {
        // The longest edge of a triangle, and which: from that corner to the next.
        std::pair<double, std::size_t> longestEdge(const Mesh& mesh, const Triangle& t)
        {
            const auto                     corners = mesh.corners(t);
            std::pair<double, std::size_t> found{0.0, 0};
            for (std::size_t i = 0; i < 3; ++i)
                found = std::max(found, {length(corners.at((i + 1) % 3) - corners.at(i)), i});
            return found;
        }

        // Cuts triangles in two until no edge is longer; nothing if that makes more than `most`.
        std::optional<std::vector<Triangle>> cutDown(Mesh& mesh, std::vector<Triangle> left, double longest, std::size_t most)
        {
            std::vector<Triangle>                            made;
            std::unordered_map<std::uint64_t, std::uint32_t> middles; // of the edges cut: the triangles on both sides use the same
            while (!left.empty())
            {
                if (made.size() + left.size() > most)
                    return std::nullopt;
                Triangle t = left.back();
                left.pop_back();
                const auto [size, edge] = longestEdge(mesh, t);
                if (size <= longest)
                {
                    made.push_back(t);
                    continue;
                }
                const std::uint32_t a      = t.v.at(edge);
                const std::uint32_t b      = t.v.at((edge + 1) % 3);
                const std::uint32_t c      = t.v.at((edge + 2) % 3);
                const auto          key    = (std::uint64_t{std::min(a, b)} << 32U) | std::max(a, b);
                const auto [middle, isNew] = middles.try_emplace(key, static_cast<std::uint32_t>(mesh.vertices.size()));
                if (isNew)
                    mesh.vertices.push_back((mesh.vertices[a] + mesh.vertices[b]) * 0.5);
                t.v = {a, middle->second, c};
                left.push_back(t);
                t.v = {middle->second, b, c};
                left.push_back(t);
            }
            return made;
        }
    } // namespace

    void subdivide(Mesh& mesh, double longest, std::size_t most, const Monitor& monitor)
    {
        std::vector<Triangle> large;
        std::erase_if(mesh.triangles, [&](const Triangle& t) {
            const bool isLarge = longestEdge(mesh, t).first > longest;
            if (isLarge)
                large.push_back(t);
            return isLarge;
        });
        const std::size_t vertices = mesh.vertices.size();
        for (bool isDone = large.empty(); !isDone; longest *= 2.0)
        {
            monitor.check();
            if (auto made = cutDown(mesh, large, longest, std::max(most, large.size())))
            {
                large  = std::move(*made);
                isDone = true;
            }
            else
                mesh.vertices.resize(vertices);
        }
        mesh.triangles.insert(mesh.triangles.end(), large.begin(), large.end());
    }

    void compact(Mesh& mesh, const Monitor& monitor)
    {
        const AtomicArray<std::uint8_t> used(monitor, mesh.vertices.size(), [](std::size_t /*v*/) { return 0; });
        forEachItem(monitor, mesh.triangles.size(), [&](std::size_t i) {
            for (const auto v : mesh.triangles[i].v)
                if (used[v].load(std::memory_order_relaxed) == 0)
                    used[v].store(1, std::memory_order_relaxed);
        });
        const auto isUsed = [&](std::size_t v) {
            return used[v].load(std::memory_order_relaxed) != 0;
        };
        const auto count = gather(
            monitor, mesh.vertices.size(), std::size_t{0}, [&](std::size_t& sum, std::size_t v) { sum += isUsed(v) ? std::size_t{1} : std::size_t{0}; },
            [](std::size_t& sum, std::size_t other) { sum += other; });
        if (count < mesh.vertices.size())
            mesh = std::move(partition(mesh, 1, [&](std::size_t v) { return isUsed(v) ? 0U : kNoGroup; }, monitor).front());
    }

    occt::RawVector<Triangle> coarser(const Mesh& mesh, double cell, const Monitor& monitor)
    {
        const Vec3 origin = bounds(mesh, monitor).min;
        const auto cellOf = [&](std::size_t v) {
            const Vec3 p    = (mesh.vertices[v] - origin) * (1.0 / cell);
            const auto part = [](double x) {
                return static_cast<std::uint64_t>(std::clamp(x, 0.0, 2'000'000.0)); // 21 bits
            };
            return (part(p.x) << 42U) | (part(p.y) << 21U) | part(p.z);
        };
        // Vertices of one cell are all in the same group: each group can look for them on its own.
        const std::size_t                       groups = Blocks(mesh.vertices.size()).size();
        std::vector<std::vector<std::uint32_t>> members(groups);
        distribute(
            monitor, mesh.vertices.size(), groups, [&](std::size_t v) { return static_cast<std::uint32_t>(scramble(cellOf(v)) % groups); },
            [&](std::size_t g, std::size_t size) { members[g].resize(size); },
            [&](std::size_t v, std::uint32_t g, std::uint32_t at) { members[g][at] = static_cast<std::uint32_t>(v); });
        occt::UninitializedVector<std::uint32_t> first(mesh.vertices.size());
        monitor.forEach(groups, [&](std::size_t g) {
            // A hash table in one piece: an allocation per cell would keep the threads waiting for each other.
            struct Slot
            {
                std::uint64_t cell   = 0;
                std::uint32_t vertex = kNone;
            };
            std::vector<Slot> slots(std::bit_ceil(members[g].size() * 2 + 1));
            for (const auto v : members[g])
            {
                const std::uint64_t own = cellOf(v);
                std::size_t         at  = (scramble(own) >> 20U) & (slots.size() - 1); // the lowest bits chose the group
                while (slots[at].vertex != kNone && slots[at].cell != own)
                    at = (at + 1) & (slots.size() - 1);
                if (slots[at].vertex == kNone)
                    slots[at] = {own, v};
                first[v] = slots[at].vertex;
            }
        });

        occt::RawVector<Triangle> triangles;
        const auto                moved = [&](std::size_t i) { return relabeled(mesh.triangles[i], [&](std::uint32_t v) { return first[v]; }); };
        distribute(
            monitor, mesh.triangles.size(), 1,
            [&](std::size_t i) {
                const Triangle t = moved(i);
                return t.v[0] == t.v[1] || t.v[1] == t.v[2] || t.v[2] == t.v[0] ? kNoGroup : 0U;
            },
            [&](std::size_t /*group*/, std::size_t size) { triangles.resize(size); },
            [&](std::size_t i, std::uint32_t /*group*/, std::uint32_t at) { triangles[at] = moved(i); });
        return triangles;
    }

    std::int32_t labelShells(Mesh& mesh, const Monitor& monitor)
    {
        const auto surfaces = connectedSurfaces(mesh, monitor);
        const auto around   = surroundings(describe(mesh, surfaces, monitor));
        forEachItem(monitor, mesh.triangles.size(), [&](std::size_t i) {
            const std::uint32_t surface = surfaces.of(mesh.triangles[i]);
            mesh.triangles[i].shell     = static_cast<std::int32_t>(around[surface] == kNone ? surface : around[surface]);
        });
        return static_cast<std::int32_t>(surfaces.count);
    }

    std::vector<Mesh> separate(Mesh mesh, const Monitor& monitor)
    {
        std::vector<Mesh> solids;
        if (mesh.triangles.empty())
            return solids;
        const auto connected = connectedSurfaces(mesh, monitor);
        if (connected.count == 1)
        {
            solids.push_back(std::move(mesh));
            return solids;
        }
        const auto surfaces = describe(mesh, connected, monitor);
        Forest     groups   = groupSurfaces(surfaces);

        // Number the groups by decreasing volume.
        std::vector<double> volumes(surfaces.size(), 0.0);
        for (std::uint32_t s = 0; s < surfaces.size(); ++s)
            volumes[groups.root(s)] += surfaces[s].volume;
        std::vector<std::uint32_t> roots;
        for (std::uint32_t s = 0; s < surfaces.size(); ++s)
            if (groups.root(s) == s)
                roots.push_back(s);
        if (roots.size() == 1)
        {
            solids.push_back(std::move(mesh));
            return solids;
        }
        std::ranges::stable_sort(roots, [&](std::uint32_t a, std::uint32_t b) { return volumes[a] > volumes[b]; });
        std::vector<std::uint32_t> solidOf(surfaces.size(), kNone);
        for (std::uint32_t i = 0; i < roots.size(); ++i)
            solidOf[roots[i]] = i;
        for (std::uint32_t s = 0; s < surfaces.size(); ++s)
            solidOf[s] = solidOf[groups.root(s)];

        return partition(
            mesh, roots.size(),
            [&](std::size_t v) {
                const std::uint32_t surface = connected.of(v);
                return surface == kNone ? kNoGroup : solidOf[surface];
            },
            monitor);
    }
} // namespace geometry::section
