#include <BRepGProp.hxx>
#include <Bnd_OBB.hxx>
#include <GProp_GProps.hxx>
#include <geometry/manifold/manifold_split.hpp>
#include <geometry/occt/build_volume_fit.hpp>
#include <geometry/occt/candidate_planes.hpp>
#include <geometry/occt/grid_split.hpp>
#include <geometry/occt/scored_bsp_split.hpp>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace geometry::occt
{
    namespace
    {
        double volumeOf(const TopoDS_Shape& shape)
        {
            GProp_GProps props;
            BRepGProp::VolumeProperties(shape, props);
            return props.Mass();
        }

        double obbVolumeOf(const Shape& shape)
        {
            const Bnd_OBB obb = manifold::meshBoundingBox(shape);
            return 8.0 * obb.XHSize() * obb.YHSize() * obb.ZHSize();
        }

        // Volume utilization of a candidate cut: enclosed volume over bounding
        // volume, summed across every resulting piece (1.0 is a perfect fit,
        // lower means more of each piece's own OBB is empty space).
        double utilization(const std::vector<Shape>& pieces)
        {
            double totalVolume    = 0.0;
            double totalObbVolume = 0.0;
            for (const Shape& piece : pieces)
            {
                totalVolume += volumeOf(piece.value());
                totalObbVolume += obbVolumeOf(piece);
            }
            return totalObbVolume > 0.0 ? totalVolume / totalObbVolume : 0.0;
        }
    } // namespace

    std::vector<Shape> scoredBspSplit(const Shape& shape, double maxX, double maxY, double maxZ, double step,
                                      int maxDepth)
    {
        if (shape.isNull())
            throw std::invalid_argument("scoredBspSplit: shape is null");
        if (!(maxX > 0.0) || !(maxY > 0.0) || !(maxZ > 0.0))
            throw std::invalid_argument("scoredBspSplit: maxX/maxY/maxZ must be strictly positive");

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
                throw std::runtime_error("scoredBspSplit: a piece still does not fit after " + std::to_string(maxDepth) + " cut(s)");

            const std::vector<GridPlane> candidates = candidatePlanes(obb, step);

            std::vector<Shape> bestPieces;
            double             bestScore = -1.0;
            for (const GridPlane& candidate : candidates)
            {
                std::vector<Shape> subPieces;
                try
                {
                    auto [firstHalf, secondHalf] = manifold::splitByPlane(piece, obb, candidate);
                    for (Shape& sub : manifold::decompose(firstHalf))
                        subPieces.push_back(std::move(sub));
                    for (Shape& sub : manifold::decompose(secondHalf))
                        subPieces.push_back(std::move(sub));
                }
                catch (const std::runtime_error&)
                {
                    continue; // a degenerate candidate (too close to an edge, etc.) - skip it
                }
                if (subPieces.size() < 2)
                    continue; // missed the piece entirely - not a useful cut

                const double score = utilization(subPieces);
                if (score > bestScore)
                {
                    bestScore  = score;
                    bestPieces = std::move(subPieces);
                }
            }
            if (bestPieces.empty())
                throw std::runtime_error("scoredBspSplit: no candidate cut separated an oversized piece "
                                         "(try a smaller step)");

            for (Shape& sub : bestPieces)
                pending.emplace_back(std::move(sub), depth + 1);
        }
        return result;
    }
} // namespace geometry::occt
