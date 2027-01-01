#include "geometry/section/triangle_tree.hpp"

#include "geometry/section/parallel.hpp"

#include <bit>
#include <cmath>
#include <functional>
#include <numeric>

namespace geometry::section
{
    namespace
    {
        // Every third bit, from the lowest: room for the two other axes.
        std::uint64_t spread(std::uint64_t x) noexcept
        {
            x &= 0xffffU;
            x = (x | (x << 16U)) & 0x0000ff0000ffULL;
            x = (x | (x << 8U)) & 0x00f00f00f00fULL;
            x = (x | (x << 4U)) & 0x0c30c30c30c3ULL;
            x = (x | (x << 2U)) & 0x249249249249ULL;
            return x;
        }
    } // namespace

    Box3 boxOf(const Mesh& mesh, std::uint32_t triangle)
    {
        Box3 box;
        for (const Vec3& p : mesh.corners(mesh.triangles[triangle]))
            box.add(p);
        return box;
    }

    std::vector<std::uint32_t> trianglesIn(const Mesh& mesh, const Box3& box, const Monitor& monitor)
    {
        return gather(
            monitor, mesh.triangles.size(), std::vector<std::uint32_t>{},
            [&](std::vector<std::uint32_t>& found, std::size_t i) {
                if (const auto t = static_cast<std::uint32_t>(i); boxOf(mesh, t).overlaps(box))
                    found.push_back(t);
            },
            [](std::vector<std::uint32_t>& all, const std::vector<std::uint32_t>& more) { all.insert(all.end(), more.begin(), more.end()); });
    }

    TriangleTree::Bounds::Bounds(const Box3& box)
    {
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            low[axis]  = std::nextafter(static_cast<float>(box.min[axis]), -kFar);
            high[axis] = std::nextafter(static_cast<float>(box.max[axis]), kFar);
        }
    }

    TriangleTree::Bounds::Bounds(const Bounds& a, const Bounds& b)
    {
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            low[axis]  = std::min(a.low[axis], b.low[axis]);
            high[axis] = std::max(a.high[axis], b.high[axis]);
        }
    }

    TriangleTree::TriangleTree(const Mesh& mesh, const Box3& within, const Monitor& monitor)
        : mesh_(&mesh)
        , triangles_(trianglesIn(mesh, within, monitor))
    {
        sort(monitor);
        const std::size_t count = (triangles_.size() + kLeaf - 1) / kLeaf;
        leaves_                 = std::bit_ceil(std::max<std::size_t>(count, 1));
        boxes_.resize(2 * leaves_);
        forEachItem(monitor, count, [&](std::size_t leaf) {
            Box3 box;
            for (const std::uint32_t t : trianglesOf(leaf))
                box.add(boxOf(*mesh_, t));
            boxes_[leaves_ + leaf] = Bounds(box);
        });
        for (std::size_t level = leaves_ / 2; level > 0; level /= 2)
            forEachItem(monitor, level, [&](std::size_t i) { boxes_[level + i] = Bounds(boxes_[2 * (level + i)], boxes_[2 * (level + i) + 1]); });
    }

    void TriangleTree::sort(const Monitor& monitor)
    {
        struct Item
        {
            std::uint64_t key      = 0;
            std::uint32_t triangle = 0;
        };

        const auto middleOf = [&](std::size_t i) { return boxOf(*mesh_, triangles_[i]).center(); };
        const Box3 all      = gather(
            monitor, triangles_.size(), Box3{}, [&](Box3& box, std::size_t i) { box.add(middleOf(i)); },
            [](Box3& box, const Box3& more) { box.add(more); });
        const Vec3 size  = all.size();
        const auto scale = [](double length) { return length > 0.0 ? 65535.0 / length : 0.0; };
        const Vec3 by{scale(size.x), scale(size.y), scale(size.z)};
        const auto keyOf = [&](std::size_t i) {
            const Vec3 p = middleOf(i) - all.min;
            return spread(static_cast<std::uint64_t>(p.x * by.x)) | (spread(static_cast<std::uint64_t>(p.y * by.y)) << 1U) |
                   (spread(static_cast<std::uint64_t>(p.z * by.z)) << 2U);
        };
        // By the highest bits first, then each group on its own.
        constexpr unsigned             kGroupBits = 9;
        constexpr unsigned             kKeyBits   = 48;
        std::vector<std::vector<Item>> groups(std::size_t{1} << kGroupBits);
        distribute(
            monitor, triangles_.size(), groups.size(), [&](std::size_t i) { return static_cast<std::uint32_t>(keyOf(i) >> (kKeyBits - kGroupBits)); },
            [&](std::size_t g, std::size_t count) { groups[g].resize(count); },
            [&](std::size_t i, std::uint32_t g, std::uint32_t at) { groups[g][at] = {keyOf(i), triangles_[i]}; });
        std::vector<std::size_t> start(groups.size());
        std::transform_exclusive_scan(groups.begin(), groups.end(), start.begin(), std::size_t{0}, std::plus<>{},
                                      [](const std::vector<Item>& group) { return group.size(); });
        const auto sortGroup = [&](std::size_t g) {
            std::ranges::stable_sort(groups[g], {}, &Item::key);
            for (std::size_t i = 0; i < groups[g].size(); ++i)
                triangles_[start[g] + i] = groups[g][i].triangle;
        };
        if (triangles_.size() < Blocks::kSmallest)
            for (std::size_t g = 0; g < groups.size(); ++g)
                sortGroup(g);
        else
            monitor.forEach(groups.size(), sortGroup);
    }
} // namespace geometry::section
