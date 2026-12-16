#include <BRepGProp.hxx>
#include <Bnd_OBB.hxx>
#include <GProp_GProps.hxx>
#include <geometry/manifold/manifold_split.hpp>
#include <geometry/occt/build_volume_fit.hpp>
#include <geometry/occt/candidate_planes.hpp>
#include <geometry/occt/grid_split.hpp>
#include <geometry/occt/scored_bsp_split.hpp>
#include <geometry/occt/weighted_bsp_split.hpp>
#include <limits>
#include <stdexcept>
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

        std::vector<Shape> cutAndSeparate(const Shape& piece, const Bnd_OBB& obb, const GridPlane& candidate)
        {
            auto [firstHalf, secondHalf] = manifold::splitByPlane(piece, obb, candidate);
            std::vector<Shape> subPieces;
            for (Shape& sub : manifold::decompose(firstHalf))
                subPieces.push_back(std::move(sub));
            for (Shape& sub : manifold::decompose(secondHalf))
                subPieces.push_back(std::move(sub));
            return subPieces;
        }

        // Cheaply estimates what cutting `piece` by `candidate` eventually
        // leads to: the two (or more) immediate sub-pieces, each then
        // completed by scoredBspSplit() - a single greedy path, not a
        // branching search - rather than trying every future candidate here
        // too (that was the first version of this function, and it was
        // exponential: see weighted_bsp_split.hpp's header). Null on a
        // candidate that fails outright, doesn't separate the piece, or
        // whose greedy completion itself fails.
        std::vector<Shape> cheapEstimate(const Shape& piece, const Bnd_OBB& obb, const GridPlane& candidate,
                                         double maxX, double maxY, double maxZ, double step, int maxDepth)
        {
            std::vector<Shape> subPieces;
            try
            {
                subPieces = cutAndSeparate(piece, obb, candidate);
            }
            catch (const std::runtime_error&)
            {
                return {};
            }
            if (subPieces.size() < 2)
                return {};

            std::vector<Shape> estimate;
            for (const Shape& sub : subPieces)
            {
                try
                {
                    auto subEstimate = scoredBspSplit(sub, maxX, maxY, maxZ, step, maxDepth);
                    for (Shape& finalPiece : subEstimate)
                        estimate.push_back(std::move(finalPiece));
                }
                catch (const std::runtime_error&)
                {
                    return {};
                }
            }
            return estimate;
        }

        // The real recursion: at each oversized piece, use cheapEstimate()
        // to score every candidate (bounded cost - each estimate is one
        // greedy pass, not a branching search), then actually commit to the
        // real sub-pieces of whichever candidate scored best, recursing the
        // same way on each. The cheap estimate only ever picks a direction;
        // it's never returned as the actual result past the first call.
        std::vector<Shape> complete(const Shape& piece, double maxX, double maxY, double maxZ, double step,
                                    double pieceCountWeight, double utilizationWeight, int depth, int maxDepth)
        {
            const Bnd_OBB obb = manifold::meshBoundingBox(piece);
            if (fitsBuildVolume(obb, maxX, maxY, maxZ))
                return {piece};
            if (depth >= maxDepth)
                throw std::runtime_error("weightedBspSplit: a piece still does not fit after reaching maxDepth");

            const std::vector<GridPlane> candidates = candidatePlanes(obb, step);

            const GridPlane* bestCandidate = nullptr;
            double           bestCost      = std::numeric_limits<double>::infinity();
            for (const GridPlane& candidate : candidates)
            {
                const auto estimate = cheapEstimate(piece, obb, candidate, maxX, maxY, maxZ, step, maxDepth - depth);
                if (estimate.empty())
                    continue;

                const double cost = pieceCountWeight * static_cast<double>(estimate.size()) - utilizationWeight * utilization(estimate);
                if (cost < bestCost)
                {
                    bestCost      = cost;
                    bestCandidate = &candidate;
                }
            }
            if (bestCandidate == nullptr)
                throw std::runtime_error("weightedBspSplit: no candidate cut could be completed for an oversized "
                                         "piece (try a smaller step or a larger maxDepth)");

            // Commit for real: split by the winning candidate again (its
            // estimate was discarded - only used to pick it) and recurse
            // properly on its actual sub-pieces.
            const auto         realSubPieces = cutAndSeparate(piece, obb, *bestCandidate);
            std::vector<Shape> result;
            for (const Shape& sub : realSubPieces)
            {
                auto subResult = complete(sub, maxX, maxY, maxZ, step, pieceCountWeight, utilizationWeight, depth + 1,
                                          maxDepth);
                for (Shape& finalPiece : subResult)
                    result.push_back(std::move(finalPiece));
            }
            return result;
        }
    } // namespace

    std::vector<Shape> weightedBspSplit(const Shape& shape, double maxX, double maxY, double maxZ, double step,
                                        double pieceCountWeight, double utilizationWeight, int maxDepth)
    {
        if (shape.isNull())
            throw std::invalid_argument("weightedBspSplit: shape is null");
        if (!(maxX > 0.0) || !(maxY > 0.0) || !(maxZ > 0.0))
            throw std::invalid_argument("weightedBspSplit: maxX/maxY/maxZ must be strictly positive");

        return complete(shape, maxX, maxY, maxZ, step, pieceCountWeight, utilizationWeight, 0, maxDepth);
    }
} // namespace geometry::occt
