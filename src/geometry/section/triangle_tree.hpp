#pragma once

#include "geometry/section/math.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace geometry::section
{
    /** @brief The box around a triangle. */
    [[nodiscard]] Box3 boxOf(const Mesh& mesh, std::uint32_t triangle);

    /** @brief The triangles of a mesh whose box touches that one, in order. */
    [[nodiscard]] std::vector<std::uint32_t> trianglesIn(const Mesh& mesh, const Box3& box, const Monitor& monitor = {});

    /**
     * @brief Finds the triangles of a mesh, or of a part of it, that are in a
     * box. The mesh must outlive it and stay as it is.
     *
     * A binary tree of boxes: each node is twice as far as its parent, and
     * leaves hold a few triangles that follow each other along a Z-order curve.
     */
    class TriangleTree
    {
      public:
        /** @param within Only the triangles whose box touches that one are looked for. */
        TriangleTree(const Mesh& mesh, const Box3& within, const Monitor& monitor = {});

        /** @brief visit(t) for each triangle whose box touches that one. */
        template <typename Visit>
        void find(const Box3& box, const Visit& visit) const
        {
            std::array<std::size_t, 64> stack{};
            std::size_t                 height = 0;
            if (boxes_[1].touches(box))
                stack[height++] = 1;
            while (height > 0)
            {
                const std::size_t node = stack[--height];
                if (node >= leaves_)
                {
                    for (const std::uint32_t t : trianglesOf(node - leaves_))
                        if (boxOf(*mesh_, t).overlaps(box))
                            visit(t);
                    continue;
                }
                for (const std::size_t child : {2 * node + 1, 2 * node})
                    if (boxes_[child].touches(box))
                        stack[height++] = child;
            }
        }

      private:
        static constexpr std::size_t kLeaf = 4;

        // A box in single precision, never smaller than the real one. Empty at first.
        struct Bounds
        {
            static constexpr float kFar = std::numeric_limits<float>::infinity();

            std::array<float, 3> low{kFar, kFar, kFar};
            std::array<float, 3> high{-kFar, -kFar, -kFar};

            Bounds() = default;
            explicit Bounds(const Box3& box);
            Bounds(const Bounds& a, const Bounds& b);

            [[nodiscard]] bool touches(const Box3& box) const noexcept
            {
                for (std::size_t axis = 0; axis < 3; ++axis)
                    if (static_cast<double>(low[axis]) > box.max[axis] || static_cast<double>(high[axis]) < box.min[axis])
                        return false;
                return true;
            }
        };

        [[nodiscard]] std::span<const std::uint32_t> trianglesOf(std::size_t leaf) const
        {
            const std::size_t first = std::min(leaf * kLeaf, triangles_.size());
            return std::span(triangles_).subspan(first, std::min(kLeaf, triangles_.size() - first));
        }

        // Along the curve.
        void sort(const Monitor& monitor);

        const Mesh*                mesh_;
        std::vector<std::uint32_t> triangles_;
        std::vector<Bounds>        boxes_;
        std::size_t                leaves_ = 1;
    };
} // namespace geometry::section
