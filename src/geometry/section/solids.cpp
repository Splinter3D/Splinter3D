#include "geometry/section/solids.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <vector>

namespace geometry::section
{
    namespace
    {
        constexpr std::uint32_t kSides = 96; // of what is round
        constexpr Vec3          kUp{0.0, 0.0, 1.0};

        std::vector<Vec2> circle(double radius)
        {
            std::vector<Vec2> points(kSides);
            for (std::uint32_t i = 0; i < kSides; ++i)
            {
                const double angle = 2.0 * std::numbers::pi * static_cast<double>(i) / kSides;
                points[i]          = {radius * std::cos(angle), radius * std::sin(angle)};
            }
            return points;
        }

        // Rings of points one over the other, each joined to the next; closed at both ends by a fan, unless the last is joined to the first.
        class Rings
        {
          public:
            explicit Rings(std::uint32_t sides)
                : sides_(sides)
            { }

            template <typename PointOf>
            void add(const PointOf& pointOf)
            {
                for (std::uint32_t i = 0; i < sides_; ++i)
                    mesh_.vertices.push_back(pointOf(i));
                ++count_;
            }

            [[nodiscard]] Mesh closed(const Vec3& first, const Vec3& last) &&
            {
                join(count_ - 1);
                const auto bottom = static_cast<std::uint32_t>(mesh_.vertices.size());
                mesh_.vertices.push_back(first);
                mesh_.vertices.push_back(last);
                const std::uint32_t top = (count_ - 1) * sides_;
                for (std::uint32_t i = 0; i < sides_; ++i)
                {
                    const std::uint32_t next = (i + 1) % sides_;
                    mesh_.triangles.push_back({{bottom, next, i}});
                    mesh_.triangles.push_back({{bottom + 1, top + i, top + next}});
                }
                return std::move(mesh_);
            }

            [[nodiscard]] Mesh around() &&
            {
                join(count_);
                return std::move(mesh_);
            }

          private:
            void join(std::uint32_t rows)
            {
                for (std::uint32_t row = 0; row < rows; ++row)
                    for (std::uint32_t i = 0; i < sides_; ++i)
                    {
                        const std::uint32_t next  = (i + 1) % sides_;
                        const std::uint32_t here  = row * sides_;
                        const std::uint32_t above = (row + 1) % count_ * sides_;
                        mesh_.triangles.push_back({{here + i, here + next, above + next}});
                        mesh_.triangles.push_back({{here + i, above + next, above + i}});
                    }
            }

            std::uint32_t sides_;
            std::uint32_t count_ = 0;
            Mesh          mesh_;
        };

        Mesh sphere(double radius)
        {
            constexpr std::uint32_t kRows = kSides / 2;
            Rings                   rings(kSides);
            for (std::uint32_t row = 1; row < kRows; ++row)
            {
                const double angle = std::numbers::pi * static_cast<double>(row) / kRows;
                const auto   ring  = circle(radius * std::sin(angle));
                rings.add([&](std::uint32_t i) { return Vec3{ring[i].x, ring[i].y, radius * (1.0 - std::cos(angle))}; });
            }
            return std::move(rings).closed({}, {0.0, 0.0, 2.0 * radius});
        }

        Mesh tube(double radius, double hole, double height)
        {
            Rings rings(kSides);
            for (const auto& edge : {std::pair{radius, 0.0}, {radius, height}, {hole, height}, {hole, 0.0}})
            {
                const auto ring = circle(edge.first);
                rings.add([&](std::uint32_t i) { return Vec3{ring[i].x, ring[i].y, edge.second}; });
            }
            return std::move(rings).around();
        }
    } // namespace

    bool Solid::isPossible() const noexcept
    {
        constexpr double kLeast = 1e-3; // mm
        switch (kind)
        {
            case SolidKind::Sphere:
                return sizes.x >= kLeast;
            case SolidKind::Cylinder:
                return sizes.x >= kLeast && sizes.y >= kLeast;
            case SolidKind::Tube:
                return sizes.x >= sizes.y + kLeast && sizes.y >= kLeast && sizes.z >= kLeast;
            case SolidKind::Box:
            case SolidKind::Cone:
            default:
                break;
        }
        return sizes.x >= kLeast && sizes.y >= kLeast && sizes.z >= kLeast;
    }

    Mesh meshOf(const Solid& solid)
    {
        if (!solid.isPossible())
            throw std::invalid_argument("There is no such solid");
        const auto& [x, y, z] = solid.sizes;
        switch (solid.kind)
        {
            case SolidKind::Cylinder:
                return meshOf(Loft{{circle(x / 2.0), 0.0}, {circle(x / 2.0), y}}, {}, kUp);
            case SolidKind::Cone:
                return meshOf(Loft{{circle(x / 2.0), 0.0}, {circle(y / 2.0), z}}, {}, kUp);
            case SolidKind::Sphere:
                return sphere(x / 2.0);
            case SolidKind::Tube:
                return tube(x / 2.0, y / 2.0, z);
            case SolidKind::Box:
            default:
                break;
        }
        const std::vector<Vec2> corners{{-x / 2.0, -y / 2.0}, {x / 2.0, -y / 2.0}, {x / 2.0, y / 2.0}, {-x / 2.0, y / 2.0}};
        Mesh                    mesh;
        for (const double height : {0.0, z})
            std::ranges::transform(corners, std::back_inserter(mesh.vertices), [&](const Vec2& p) { return Vec3{p.x, p.y, height}; });
        for (const auto& [a, b, c, d] : {std::array<std::uint32_t, 4>{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}})
        {
            mesh.triangles.push_back({{a, b, c}});
            mesh.triangles.push_back({{a, c, d}});
        }
        return mesh;
    }

    Mesh meshOf(const Loft& loft, const Vec3& at, const Vec3& normal)
    {
        const Basis basis = Basis::around(normal);
        const auto  place = [&](const Vec2& p, double height) { return at + basis.u * p.x + basis.v * p.y + basis.n * height; };
        Rings       rings(static_cast<std::uint32_t>(loft.front().outline.size()));
        for (const Ring& ring : loft)
            rings.add([&](std::uint32_t i) { return place(ring.outline[i], ring.height); });
        const auto middle = [&](const Ring& ring) {
            const Vec2 sum = std::accumulate(ring.outline.begin(), ring.outline.end(), Vec2{});
            return place(sum * (1.0 / static_cast<double>(ring.outline.size())), ring.height);
        };
        return std::move(rings).closed(middle(loft.front()), middle(loft.back()));
    }

    Mesh holeAt(const Vec3& at, const Vec3& normal, double diameter, double depth)
    {
        // Up to where the surface is, were it as curved as the hole is wide.
        const double over = std::max(1.0, diameter / 2.0);
        return meshOf(Loft{{circle(diameter / 2.0), -over}, {circle(diameter / 2.0), depth}}, at, -normal);
    }
} // namespace geometry::section
