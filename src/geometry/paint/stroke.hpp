#pragma once

#include "geometry/occt/mesh_pick_index.hpp"
#include "geometry/occt/parallel_for.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/section/math.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace geometry::paint
{
    /**
     * @brief What a round brush covers of a mesh, as it goes over it.
     *
     * A triangle is covered if its middle is in the ball the brush is. Those
     * too large for that to look round are cut in two, again and again, near
     * the edge of the ball: the surface stays exactly as it was, and as closed,
     * since whether an edge is cut depends on that edge only, whichever
     * triangle it is looked at from. Fine meshes are never cut.
     *
     * The mesh itself does not change: take() gives the one with the cuts.
     */
    class Stroke
    {
      public:
        using Corners = std::array<section::Vec3, 3>;

        /**
         * @param shape A mesh.
         * @param index That of its triangles.
         * @param radius Of the brush, in the mesh's coordinates.
         */
        Stroke(occt::Shape shape, std::shared_ptr<const occt::MeshPickIndex> index, double radius);

        /**
         * @brief Puts the brush there, seen from the side `towardsEye` points to:
         * what faces the other way is not covered, so nothing comes through
         * thin walls.
         *
         * @return The triangles covered now that were not before.
         */
        std::vector<Corners> dab(const section::Vec3& center, const section::Vec3& towardsEye);

        /** @brief Whether it goes over that shape, rather than one that took its place. */
        [[nodiscard]] bool isOf(const occt::Shape& shape) const noexcept
        {
            return shape_.value().IsSame(shape.value());
        }

        struct Result
        {
            occt::Shape                shape;   ///< the same one, if nothing was cut
            std::vector<std::uint32_t> added;   ///< the triangle each of those after the mesh's own is a piece of
            std::vector<std::uint32_t> covered; ///< of `shape`
        };

        /** @brief What dab() covered. Triangles that were not cut keep their places. */
        [[nodiscard]] Result take(const occt::ParallelFor& parallelFor = {}) const;

      private:
        using Nodes = std::array<std::uint32_t, 3>; // numbers from 0: the mesh's, then those added

        struct Piece
        {
            Nodes nodes{};
            bool  isCovered = false;
        };

        // The triangles of the mesh the brush cuts or covers, and those it must cut with them.
        [[nodiscard]] std::vector<std::uint32_t> reached(const section::Vec3& center) const;
        // Whether an edge is too long where the brush is.
        [[nodiscard]] bool isCut(const section::Vec3& a, const section::Vec3& b, const section::Vec3& center) const;
        // Cuts a triangle down, then adds what is left of it.
        void cut(const Piece& whole, const section::Vec3& center, std::vector<Piece>& pieces);

        [[nodiscard]] section::Vec3 at(std::uint32_t node) const;
        [[nodiscard]] Corners       cornersOf(const Nodes& nodes) const;
        [[nodiscard]] Nodes         nodesOf(std::uint32_t triangle) const;
        // The node in the middle of an edge, the same for both its triangles.
        std::uint32_t middleOf(std::uint32_t a, std::uint32_t b);

        occt::Shape                                           shape_;
        std::shared_ptr<const occt::MeshPickIndex>            index_;
        double                                                radius_ = 0.0;
        double                                                finest_ = 0.0; // the edges shorter than that are not cut
        std::uint32_t                                         own_    = 0;   // how many nodes the mesh has
        std::vector<section::Vec3>                            nodes_;        // those added
        std::unordered_map<std::uint64_t, std::uint32_t>      middles_;
        std::unordered_map<std::uint32_t, std::vector<Piece>> pieces_;  // of the triangles that were cut
        std::unordered_set<std::uint32_t>                     covered_; // the others
    };
} // namespace geometry::paint
