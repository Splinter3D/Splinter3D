#include <BRepGProp.hxx>
#include <Bnd_OBB.hxx>
#include <GProp_GProps.hxx>
#include <algorithm>
#include <cmath>
#include <geometry/manifold/manifold_split.hpp>
#include <geometry/occt/beam_search_split.hpp>
#include <geometry/occt/build_volume_fit.hpp>
#include <geometry/occt/candidate_planes.hpp>
#include <limits>
#include <optional>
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

        bool fitsPiece(const Shape& piece, double maxX, double maxY, double maxZ)
        {
            return fitsBuildVolume(manifold::meshBoundingBox(piece), maxX, maxY, maxZ);
        }

        // One candidate cutting plan, possibly still mid-way through: some
        // pieces already fit, some may not yet.
        struct PartialSolution
        {
            std::vector<Shape> pieces;
        };

        bool isComplete(const PartialSolution& solution, double maxX, double maxY, double maxZ)
        {
            for (const Shape& piece : solution.pieces)
                if (!fitsPiece(piece, maxX, maxY, maxZ))
                    return false;
            return true;
        }

        // Index of the largest (by volume) still-oversized piece, if any.
        std::optional<std::size_t> largestOversized(const PartialSolution& solution, double maxX, double maxY,
                                                    double maxZ)
        {
            std::optional<std::size_t> best;
            double                     bestVolume = -1.0;
            for (std::size_t i = 0; i < solution.pieces.size(); ++i)
            {
                if (fitsPiece(solution.pieces[i], maxX, maxY, maxZ))
                    continue;
                const double volume = volumeOf(solution.pieces[i].value());
                if (volume > bestVolume)
                {
                    bestVolume = volume;
                    best       = i;
                }
            }
            return best;
        }

        double cost(const PartialSolution& solution, double pieceCountWeight, double utilizationWeight)
        {
            double totalVolume    = 0.0;
            double totalObbVolume = 0.0;
            for (const Shape& piece : solution.pieces)
            {
                totalVolume += volumeOf(piece.value());
                totalObbVolume += obbVolumeOf(piece);
            }
            const double utilization = totalObbVolume > 0.0 ? totalVolume / totalObbVolume : 0.0;
            return pieceCountWeight * static_cast<double>(solution.pieces.size()) - utilizationWeight * utilization;
        }

        // Simplification of the report's "near-duplicate" elimination (see
        // beam_search_split.hpp): same piece count, sorted piece volumes
        // matching pairwise within 1%.
        bool looksLikeDuplicate(const PartialSolution& a, const PartialSolution& b)
        {
            if (a.pieces.size() != b.pieces.size())
                return false;

            std::vector<double> volumesA;
            std::vector<double> volumesB;
            for (const Shape& piece : a.pieces)
                volumesA.push_back(volumeOf(piece.value()));
            for (const Shape& piece : b.pieces)
                volumesB.push_back(volumeOf(piece.value()));
            std::sort(volumesA.begin(), volumesA.end());
            std::sort(volumesB.begin(), volumesB.end());

            for (std::size_t i = 0; i < volumesA.size(); ++i)
            {
                const double scale = std::max({1.0, std::abs(volumesA[i]), std::abs(volumesB[i])});
                if (std::abs(volumesA[i] - volumesB[i]) > 0.01 * scale)
                    return false;
            }
            return true;
        }

        // Cuts `solution`'s largest still-oversized piece by every candidate
        // plane, one resulting partial solution per candidate; `solution`
        // itself, unchanged, if it is already complete (nothing to cut).
        std::vector<PartialSolution> expand(const PartialSolution& solution, double maxX, double maxY, double maxZ,
                                            double step)
        {
            const auto targetIndex = largestOversized(solution, maxX, maxY, maxZ);
            if (!targetIndex)
                return {solution};

            const Shape&  target = solution.pieces[*targetIndex];
            const Bnd_OBB obb    = manifold::meshBoundingBox(target);

            std::vector<PartialSolution> next;
            for (const GridPlane& candidate : candidatePlanes(obb, step))
            {
                std::vector<Shape> subPieces;
                try
                {
                    auto [firstHalf, secondHalf] = manifold::splitByPlane(target, obb, candidate);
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

                PartialSolution expanded;
                expanded.pieces.reserve(solution.pieces.size() - 1 + subPieces.size());
                for (std::size_t i = 0; i < solution.pieces.size(); ++i)
                    if (i != *targetIndex)
                        expanded.pieces.push_back(solution.pieces[i]);
                for (Shape& sub : subPieces)
                    expanded.pieces.push_back(std::move(sub));
                next.push_back(std::move(expanded));
            }
            return next;
        }
    } // namespace

    std::vector<Shape> beamSearchSplit(const Shape& shape, double maxX, double maxY, double maxZ, double step,
                                       int beamWidth, double pieceCountWeight, double utilizationWeight,
                                       int maxIterations)
    {
        if (shape.isNull())
            throw std::invalid_argument("beamSearchSplit: shape is null");
        if (!(maxX > 0.0) || !(maxY > 0.0) || !(maxZ > 0.0))
            throw std::invalid_argument("beamSearchSplit: maxX/maxY/maxZ must be strictly positive");
        if (!(beamWidth > 0))
            throw std::invalid_argument("beamSearchSplit: beamWidth must be strictly positive");

        std::vector<PartialSolution> beam{PartialSolution{{shape}}};

        for (int iteration = 0; iteration < maxIterations; ++iteration)
        {
            bool anyIncomplete = false;
            for (const PartialSolution& solution : beam)
                if (!isComplete(solution, maxX, maxY, maxZ))
                    anyIncomplete = true;
            if (!anyIncomplete)
                break;

            std::vector<PartialSolution> candidates;
            for (const PartialSolution& solution : beam)
                for (PartialSolution& next : expand(solution, maxX, maxY, maxZ, step))
                    candidates.push_back(std::move(next));
            if (candidates.empty())
                throw std::runtime_error("beamSearchSplit: the beam could not be advanced (every candidate on "
                                         "every still-oversized piece failed)");

            std::sort(candidates.begin(), candidates.end(),
                      [pieceCountWeight, utilizationWeight](const PartialSolution& a, const PartialSolution& b) {
                          return cost(a, pieceCountWeight, utilizationWeight) < cost(b, pieceCountWeight, utilizationWeight);
                      });

            std::vector<PartialSolution> kept;
            for (PartialSolution& candidate : candidates)
            {
                if (static_cast<int>(kept.size()) >= beamWidth)
                    break;
                bool duplicate = false;
                for (const PartialSolution& already : kept)
                    if (looksLikeDuplicate(candidate, already))
                    {
                        duplicate = true;
                        break;
                    }
                if (!duplicate)
                    kept.push_back(std::move(candidate));
            }
            beam = std::move(kept);
        }

        const PartialSolution* best     = nullptr;
        double                 bestCost = std::numeric_limits<double>::infinity();
        for (const PartialSolution& solution : beam)
        {
            if (!isComplete(solution, maxX, maxY, maxZ))
                continue;
            const double c = cost(solution, pieceCountWeight, utilizationWeight);
            if (c < bestCost)
            {
                bestCost = c;
                best     = &solution;
            }
        }
        if (best == nullptr)
            throw std::runtime_error("beamSearchSplit: no partial solution finished within maxIterations");

        return best->pieces;
    }
} // namespace geometry::occt
