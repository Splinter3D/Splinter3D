#include "rendering/renderer/figure.hpp"

#include "geometry/section/parallel.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace rendering
{
    namespace
    {
        using geometry::section::Mesh;
        using geometry::section::Monitor;
        using geometry::section::Vec3;

        constexpr std::size_t kFewTriangles = 20'000; // drawn as they are
        constexpr double      kFinest       = 500.0;  // cells along the figure, at its finest
        constexpr double      kNextLevel    = 3.0;    // how much coarser each version is
        constexpr std::size_t kMostLevels   = 4;
        constexpr double      kSmooth       = 0.8; // cosine: neighbours this close in direction are one smooth surface

        Figure::Normal packed(const Vec3& n)
        {
            const auto pack = [](double v) { return static_cast<std::int8_t>(std::lround(std::clamp(v, -1.0, 1.0) * 127.0)); };
            return {pack(n.x), pack(n.y), pack(n.z)};
        }

        // What a triangle was before the mesh got coarser.
        struct Original
        {
            Figure::Normal facing{};
            float          longest = 0.0F; // of its sides, mm
        };

        // The triangles around each vertex.
        class Around
        {
          public:
            explicit Around(const Figure::Level& level)
                : first_(level.points.size() + 1, 0)
                , triangles_(level.triangles.size() * 3)
            {
                for (const auto& t : level.triangles)
                    for (const auto v : t)
                        ++first_[v + 1];
                for (std::size_t v = 1; v < first_.size(); ++v)
                    first_[v] += first_[v - 1];
                std::vector<std::uint32_t> next(first_.begin(), first_.end() - 1);
                for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(level.triangles.size()); ++i)
                    for (const auto v : level.triangles[i])
                        triangles_[next[v]++] = i;
            }

            [[nodiscard]] std::span<const std::uint32_t> of(std::uint32_t vertex) const
            {
                return std::span(triangles_).subspan(first_[vertex], first_[vertex + 1] - first_[vertex]);
            }

          private:
            std::vector<std::uint32_t> first_; // those of vertex v are triangles_[first_[v]] and on, up to first_[v + 1]
            std::vector<std::uint32_t> triangles_;
        };

        // originals: by Triangle::shell; empty if the mesh is as it was.
        Figure::Level levelOf(const Mesh& mesh, double cell, const std::vector<Original>& originals, const Monitor& monitor)
        {
            Figure::Level level;
            level.cell = cell;
            level.points.resize(mesh.vertices.size());
            geometry::section::forEachItem(monitor, mesh.vertices.size(), [&](std::size_t i) {
                const Vec3& p   = mesh.vertices[i];
                level.points[i] = {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
            });

            const std::size_t count = mesh.triangles.size();
            std::vector<Vec3> facing(count); // as long as twice the triangle's area: large ones count more
            level.triangles.resize(count);
            level.normals.resize(count);
            geometry::section::forEachItem(monitor, count, [&](std::size_t i) {
                const auto c       = mesh.corners(mesh.triangles[i]);
                facing[i]          = cross(c[1] - c[0], c[2] - c[0]);
                level.triangles[i] = mesh.triangles[i].v;
            });

            const Around around(level);
            geometry::section::forEachItem(monitor, count, [&](std::size_t i) {
                // A cut is flat, and must look so: its long triangles are a
                // little askew once their corners have moved.
                if (!originals.empty())
                    if (const Original& before = originals[static_cast<std::size_t>(mesh.triangles[i].shell)]; static_cast<double>(before.longest) > 2.0 * cell)
                    {
                        level.normals[i].fill(before.facing);
                        return;
                    }
                const Vec3 own = normalized(facing[i]);
                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    Vec3 sum;
                    for (const std::uint32_t neighbour : around.of(level.triangles[i][corner]))
                        if (const Vec3& other = facing[neighbour]; dot(own, other) >= kSmooth * length(other))
                            sum = sum + other;
                    level.normals[i][corner] = packed(normalized(sum));
                }
            });
            return level;
        }
    } // namespace

    Figure::Figure(Mesh mesh, const Monitor& monitor)
        : box_(geometry::section::bounds(mesh, monitor))
    {
        const Vec3 size = box_.size();
        double     cell = std::max({size.x, size.y, size.z}) / kFinest;
        if (mesh.triangles.size() <= kFewTriangles)
        {
            levels_.push_back(levelOf(mesh, 0.0, {}, monitor));
            return;
        }
        std::vector<Original> originals(mesh.triangles.size());
        geometry::section::forEachItem(monitor, mesh.triangles.size(), [&](std::size_t i) {
            const auto c            = mesh.corners(mesh.triangles[i]);
            originals[i]            = {packed(normalized(cross(c[1] - c[0], c[2] - c[0]))),
                                       static_cast<float>(std::max({length(c[1] - c[0]), length(c[2] - c[1]), length(c[0] - c[2])}))};
            mesh.triangles[i].shell = static_cast<std::int32_t>(i); // coarser() keeps it
        });
        while (levels_.empty() || (levels_.size() < kMostLevels && levels_.back().triangles.size() > kFewTriangles))
        {
            mesh.triangles = geometry::section::coarser(mesh, cell, monitor);
            geometry::section::compact(mesh, monitor);
            levels_.push_back(levelOf(mesh, cell, originals, monitor));
            cell *= kNextLevel;
        }
    }

    const Figure::Level& Figure::forPixel(double millimeters) const
    {
        const Level* best = &levels_.front();
        for (const auto& level : levels_)
            if (level.cell <= millimeters)
                best = &level;
        return *best;
    }
} // namespace rendering
