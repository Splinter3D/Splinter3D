#pragma once

#include "geometry/occt/parallel_for.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/section/math.hpp"
#include "geometry/section/monitor.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace geometry::section
{
    /** @brief Triangle::cut of a triangle that was in the model from the start. */
    inline constexpr std::int32_t kModelSurface = -1;
    /** @brief Triangle::cut of a triangle of what a joint adds to a part (a peg). */
    inline constexpr std::int32_t kPlugSurface = -2;
    /** @brief Triangle::cut of a triangle of what a joint takes out of a part (a hole). */
    inline constexpr std::int32_t kSocketSurface = -3;

    struct Triangle
    {
        std::array<std::uint32_t, 3> v{};                   // counter-clockwise seen from outside
        std::int32_t                 cut   = kModelSurface; // the cut whose flat face it is part of, or one of the above
        std::int32_t                 shell = 0;             // which connected surface of the original model it comes from
    };

    /** @brief The same triangle, its vertices numbered otherwise: `number` gives the new number of each. */
    template <typename Number>
    [[nodiscard]] Triangle relabeled(Triangle triangle, const Number& number)
    {
        std::ranges::transform(triangle.v, triangle.v.begin(), number);
        return triangle;
    }

    /**
     * @brief The triangle mesh sectioning works on: shared vertices, and what
     * each triangle is part of.
     *
     * Unlike occt::Shape it can be edited in place, and stores its vertices in
     * double precision, so points computed on a cut stay on it.
     */
    struct Mesh
    {
        // What resize() adds to these is garbage until written: millions of
        // elements are, by the threads that compute them.
        occt::RawVector<Vec3>     vertices;
        occt::RawVector<Triangle> triangles;

        /** @brief The three corners of a triangle. */
        [[nodiscard]] std::array<Vec3, 3> corners(const Triangle& t) const
        {
            return {vertices[t.v[0]], vertices[t.v[1]], vertices[t.v[2]]};
        }
    };

    /**
     * @brief The mesh of a shape made of triangles (see occt::Shape::fromMesh()).
     *
     * @throws SectionError if the shape is not a mesh.
     */
    [[nodiscard]] Mesh fromShape(const occt::Shape& shape, const Monitor& monitor = {});

    /** @brief The mesh as a shape, its nodes stored in the given precision. */
    [[nodiscard]] occt::Shape toShape(const Mesh& mesh, occt::Shape::Precision precision = occt::Shape::Precision::Single, const Monitor& monitor = {});

    [[nodiscard]] Box3 bounds(const Mesh& mesh, const Monitor& monitor = {});

    /** @brief Volume enclosed; negative if the triangles face inwards. */
    [[nodiscard]] double volumeOf(const Mesh& mesh, const Monitor& monitor = {});

    /** @brief The middle of the volume enclosed: where its weight acts. */
    [[nodiscard]] Vec3 centroid(const Mesh& mesh, const Monitor& monitor = {});

    /**
     * @brief Whether every edge joins two triangles that agree on which side
     * is out: the surface has no hole, and encloses a solid.
     */
    [[nodiscard]] bool isClosed(const Mesh& mesh, const Monitor& monitor = {});

    /** @brief How many edges have no matching neighbour (0 when isClosed()). Slower than isClosed(). */
    [[nodiscard]] std::size_t openEdgeCount(const Mesh& mesh, const Monitor& monitor = {});

    /**
     * @brief Merges vertices closer than tolerance (mm) and drops the
     * triangles that collapse.
     */
    void weld(Mesh& mesh, double tolerance);

    /** @brief For each point, the first one within tolerance of it that stays (itself, for those that do): what weld() goes by. */
    [[nodiscard]] std::vector<std::uint32_t> mergeNear(std::span<const Vec3> points, double tolerance);

    /**
     * @brief Drops the connected surfaces that enclose next to nothing:
     * thinner than that (mm), on average. Returns how many solids are left,
     * one inside a cavity of another included.
     */
    std::size_t dropFlakes(Mesh& mesh, double thickness, const Monitor& monitor = {});

    /**
     * @brief Makes a mesh as good a solid as it can cheaply be: turns it
     * right side out, and closes hairline cracks (vertices that should be
     * one, as some STL exporters write) by welding within a small fraction
     * of its size, then fills the holes too small to matter once printed (2 mm
     * across, or a hundredth of the model). Leaves larger ones alone, and
     * everything away from them as it is. Drops the vertices no triangle uses.
     *
     * @return Whether the result isClosed().
     */
    bool repair(Mesh& mesh, const Monitor& monitor = {});

    /** @brief Drops the vertices no triangle uses. */
    void compact(Mesh& mesh, const Monitor& monitor = {});

    /**
     * @brief Numbers the connected surfaces of a mesh into Triangle::shell,
     * a cavity getting the number of the surface around it; returns how many
     * connected surfaces there are.
     */
    std::int32_t labelShells(Mesh& mesh, const Monitor& monitor = {});

    /**
     * @brief Cuts triangles in two until no edge is longer than that, for what
     * is known at vertices to show in between. The surface stays the same,
     * and as closed as it was. Edges may stay longer, as long as it takes for
     * the triangles cut not to become more than `most`.
     */
    void subdivide(Mesh& mesh, double longest, std::size_t most, const Monitor& monitor = {});

    /**
     * @brief The triangles of a coarser version of a mesh, on the same
     * vertices: all those in one cell of a grid become the first of them, and
     * triangles that collapse are dropped. No surface moves by more than a
     * cell's diagonal, and a closed one stays closed.
     */
    [[nodiscard]] occt::RawVector<Triangle> coarser(const Mesh& mesh, double cell, const Monitor& monitor = {});

    /**
     * @brief The separate solids a mesh is made of, largest first.
     *
     * A surface facing inwards (a cavity) stays with the solid around it.
     * Pieces of different original shells (Triangle::shell) that overlap stay
     * together as well: sculpted models are often several closed surfaces
     * pushed into one another, printed as one.
     */
    [[nodiscard]] std::vector<Mesh> separate(Mesh mesh, const Monitor& monitor = {});
} // namespace geometry::section
