#include <Bnd_OBB.hxx>
#include <geometry/manifold/manifold_split.hpp>
#include <geometry/occt/bsp_split.hpp>
#include <geometry/occt/build_volume_fit.hpp>
#include <geometry/occt/grid_split.hpp>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace geometry::occt
{
    namespace
    {
        GridPlane::Axis longestAxis(const Bnd_OBB& box)
        {
            if (box.XHSize() >= box.YHSize() && box.XHSize() >= box.ZHSize())
                return GridPlane::Axis::X;
            if (box.YHSize() >= box.ZHSize())
                return GridPlane::Axis::Y;
            return GridPlane::Axis::Z;
        }
    } // namespace

    std::vector<Shape> greedyBspSplit(const Shape& shape, double maxX, double maxY, double maxZ, int maxDepth)
    {
        if (shape.isNull())
            throw std::invalid_argument("greedyBspSplit: shape is null");
        if (!(maxX > 0.0) || !(maxY > 0.0) || !(maxZ > 0.0))
            throw std::invalid_argument("greedyBspSplit: maxX/maxY/maxZ must be strictly positive");

        std::vector<Shape>                 result;
        std::vector<std::pair<Shape, int>> pending;
        pending.emplace_back(shape, 0);

        while (!pending.empty())
        {
            auto [piece, depth] = std::move(pending.back());
            pending.pop_back();

            const Bnd_OBB obb = manifold::meshBoundingBox(piece);
            if (fitsBuildVolume(obb, maxX, maxY, maxZ))
            {
                result.push_back(std::move(piece));
                continue;
            }
            if (depth >= maxDepth)
                throw std::runtime_error("greedyBspSplit: a piece still does not fit after " + std::to_string(maxDepth) + " cut(s)");

            // Greedy baseline: one cut, through the midpoint of the longest axis - no
            // candidate scoring yet (see the header comment on why this isn't optimal).
            const GridPlane plane        = GridPlane{longestAxis(obb), 0.0};
            auto [firstHalf, secondHalf] = manifold::splitByPlane(piece, obb, plane);
            for (Shape& sub : manifold::decompose(firstHalf))
                pending.emplace_back(std::move(sub), depth + 1);
            for (Shape& sub : manifold::decompose(secondHalf))
                pending.emplace_back(std::move(sub), depth + 1);
        }
        return result;
    }
} // namespace geometry::occt
