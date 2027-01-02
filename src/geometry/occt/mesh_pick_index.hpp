#pragma once

// Must come before any OCCT header (see the file).
#include "geometry/occt/shape.hpp"
#include "geometry/occt/windows_prelude.hpp"
// clang-format off: keep the prelude first
#include "geometry/occt/parallel_for.hpp"
// clang-format on

#include <Poly_Triangulation.hxx>
#include <array>
#include <cstdint>
#include <functional>
#include <gp_Lin.hxx>
#include <gp_Trsf.hxx>
#include <gp_XYZ.hxx>
#include <memory>
#include <optional>
#include <vector>

namespace geometry::occt
{
    /**
     * @brief Finds where a line meets a shape's triangles, fast: a bounding
     * volume tree over every triangle of its faces' triangulations.
     *
     * Triangles are ordered along a Morton (Z-order) curve of their centres,
     * by a parallel radix sort, and the tree splits that order in halves:
     * subtrees are built in parallel, each triangle read once for the leaf
     * boxes. Still a full pass over the mesh (Lucy, 28 M triangles: well
     * under a second on many cores), so it is meant for a background
     * thread; the shape's
     * triangulations must not change meanwhile (they never do: a new mesh
     * is a new triangulation). Queries are cheap and const, so any thread
     * may run them once it is built.
     */
    class MeshPickIndex
    {
      public:
        /**
         * @brief The index of shape's triangles, in its own coordinates;
         * nullptr if it has none. The work is spread with parallelFor (empty:
         * this thread); the index is the same either way.
         */
        [[nodiscard]] static std::shared_ptr<const MeshPickIndex> build(const Shape& shape, const ParallelFor& parallelFor = {});

        /**
         * @brief Parameter along ray (gp_Lin::Location() + t * Direction())
         * of the triangle hit first coming from far back along the direction,
         * i.e. the smallest t over all hits (it may be negative); empty if
         * the line misses. Edges and corners count as hits.
         */
        [[nodiscard]] std::optional<double> intersect(const gp_Lin& ray) const;

        /** @brief A point of the surface: where along the ray, and the unit vector out of the triangle there, towards where the ray comes from. */
        struct Hit
        {
            double                along = 0.0;
            std::array<double, 3> normal{};
            std::uint32_t         triangle = 0; // its place among the shape's, from 0
        };

        /** @brief intersect(), with which way the surface faces. */
        [[nodiscard]] std::optional<Hit> findHit(const gp_Lin& ray) const;

        /** @brief intersect(), for layers without OCCT: the line through origin along direction (not null). */
        [[nodiscard]] std::optional<double> intersect(const std::array<double, 3>& origin, const std::array<double, 3>& direction) const;

        /** @brief visit(triangle) for each of those near a point: some may be further than that, by the size of a leaf. */
        void visitNear(const std::array<double, 3>& point, double within, const std::function<void(std::uint32_t triangle)>& visit) const;

        /**
         * @brief The triangle nearest to a point of a surface that faces
         * `normal` there, among those no further than `within` that face
         * the same way, more or less; any way, if `normal` is null.
         */
        [[nodiscard]] std::optional<std::uint32_t> closest(const std::array<double, 3>& point, const std::array<double, 3>& normal, double within) const;

        /** @brief The corners of a triangle, in the shape's coordinates. */
        [[nodiscard]] std::array<std::array<double, 3>, 3> cornersOf(std::uint32_t triangle) const;

        /** @brief A box around every triangle (min x, y, z, then max x, y, z), in the shape's coordinates. */
        [[nodiscard]] std::array<double, 6> bounds() const;

      private:
        struct Face
        {
            occ::handle<Poly_Triangulation> mesh;
            gp_Trsf                         location;
            bool                            moved = false;
            std::uint32_t                   first = 0; // its first triangle's id
        };

        // A box around triangles_[start, start + count) for a leaf; for an
        // inner node (count == 0) its children are the next node and `right`.
        struct Node
        {
            std::array<float, 3> min{};
            std::array<float, 3> max{};
            std::uint32_t        start = 0;
            std::uint32_t        count = 0;
            std::uint32_t        right = 0;
        };

        class Builder;

        void   corners(std::uint32_t triangle, gp_XYZ& a, gp_XYZ& b, gp_XYZ& c) const;
        double hitTriangle(std::uint32_t triangle, const gp_XYZ& origin, const gp_XYZ& direction, bool& hit) const;
        // How far a point is from a node's box, squared; 0 inside.
        static double awayFrom(const Node& node, const gp_XYZ& point);
        // Where the line enters a node's box (-infinity..+infinity), or nothing.
        static std::optional<double> enter(const Node& node, const gp_XYZ& origin, const gp_XYZ& direction);

        // A triangle on the line, and where.
        struct Nearest
        {
            double        along    = 0.0;
            std::uint32_t triangle = 0;
        };

        [[nodiscard]] std::optional<Nearest> nearest(const gp_XYZ& origin, const gp_XYZ& direction) const;
        // The nearest hit among a leaf's triangles, into best if nearer.
        void hitLeaf(const Node& leaf, const gp_XYZ& origin, const gp_XYZ& direction, std::optional<Nearest>& best) const;

        std::vector<Face>          faces_;
        std::vector<std::uint32_t> triangles_; // ids, in leaf order
        std::vector<Node>          nodes_;
    };
} // namespace geometry::occt
