#pragma once

#include "geometry/section/mesh.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <utility>
#include <vector>

namespace tests::support
{
    /** @brief A box, as 12 triangles facing outwards. */
    inline geometry::section::Mesh makeBox(const geometry::section::Vec3& min, const geometry::section::Vec3& max)
    {
        geometry::section::Mesh mesh;
        for (std::uint32_t i = 0; i < 8; ++i)
            mesh.vertices.push_back({(i & 1U) != 0 ? max.x : min.x, (i & 2U) != 0 ? max.y : min.y, (i & 4U) != 0 ? max.z : min.z});
        for (const auto& [a, b, c, d] : {std::array<std::uint32_t, 4>{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}})
        {
            mesh.triangles.push_back({{a, b, c}});
            mesh.triangles.push_back({{a, c, d}});
        }
        return mesh;
    }

    /** @brief The same surface facing the other way: a cavity. */
    inline geometry::section::Mesh insideOut(geometry::section::Mesh mesh)
    {
        for (auto& t : mesh.triangles)
            std::swap(t.v[1], t.v[2]);
        return mesh;
    }

    /** @brief Several surfaces in one mesh, as an STL file holding them all would give. */
    inline geometry::section::Mesh combine(const std::vector<geometry::section::Mesh>& meshes)
    {
        geometry::section::Mesh all;
        for (const auto& mesh : meshes)
        {
            const auto base = static_cast<std::uint32_t>(all.vertices.size());
            all.vertices.insert(all.vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
            for (auto t : mesh.triangles)
            {
                for (auto& v : t.v)
                    v += base;
                all.triangles.push_back(t);
            }
        }
        return all;
    }

    /**
     * @brief A profile (distance to the axis, height) turned around Z. Points
     * go counter-clockwise with the distance as abscissa, and close the ring
     * they draw: a torus-like solid.
     */
    inline geometry::section::Mesh revolve(const std::vector<geometry::section::Vec2>& profile, std::uint32_t segments)
    {
        geometry::section::Mesh mesh;
        const auto              count = static_cast<std::uint32_t>(profile.size());
        for (std::uint32_t s = 0; s < segments; ++s)
        {
            const double angle = 2.0 * std::numbers::pi * static_cast<double>(s) / static_cast<double>(segments);
            for (const auto& p : profile)
                mesh.vertices.push_back({p.x * std::cos(angle), p.x * std::sin(angle), p.y});
        }
        for (std::uint32_t s = 0; s < segments; ++s)
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const std::uint32_t a = s * count + i;
                const std::uint32_t b = s * count + (i + 1) % count;
                const std::uint32_t c = ((s + 1) % segments) * count + (i + 1) % count;
                const std::uint32_t d = ((s + 1) % segments) * count + i;
                mesh.triangles.push_back({{a, d, c}});
                mesh.triangles.push_back({{a, c, b}});
            }
        return mesh;
    }

    /** @brief A ring of round section around Z. */
    inline geometry::section::Mesh makeTorus(double radius, double thickness, std::uint32_t segments = 48)
    {
        std::vector<geometry::section::Vec2> profile;
        for (std::uint32_t i = 0; i < segments / 2; ++i)
        {
            const double angle = 4.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(segments);
            profile.push_back({radius + thickness * std::cos(angle), thickness * std::sin(angle)});
        }
        return revolve(profile, segments);
    }

    /** @brief A sphere, from an octahedron split `levels` times. */
    inline geometry::section::Mesh makeSphere(const geometry::section::Vec3& center, double radius, int levels = 4)
    {
        using geometry::section::Mesh;
        using geometry::section::Vec3;
        Mesh mesh;
        mesh.vertices = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (const auto& v : {std::array<std::uint32_t, 3>{0, 2, 4}, {2, 1, 4}, {1, 3, 4}, {3, 0, 4}, {2, 0, 5}, {1, 2, 5}, {3, 1, 5}, {0, 3, 5}})
            mesh.triangles.push_back({v});
        for (int level = 0; level < levels; ++level)
        {
            Mesh finer;
            finer.vertices = mesh.vertices;
            for (const auto& t : mesh.triangles)
            {
                std::array<std::uint32_t, 3> middle{};
                for (std::size_t i = 0; i < 3; ++i)
                {
                    middle[i] = static_cast<std::uint32_t>(finer.vertices.size());
                    finer.vertices.push_back(normalized(mesh.vertices[t.v[i]] + mesh.vertices[t.v[(i + 1) % 3]]));
                }
                finer.triangles.push_back({{t.v[0], middle[0], middle[2]}});
                finer.triangles.push_back({{middle[0], t.v[1], middle[1]}});
                finer.triangles.push_back({{middle[2], middle[1], t.v[2]}});
                finer.triangles.push_back({middle});
            }
            geometry::section::weld(finer, 1e-9); // the middle of an edge was added by both its triangles
            mesh = std::move(finer);
        }
        for (auto& v : mesh.vertices)
            v = center + v * radius;
        return mesh;
    }
} // namespace tests::support
