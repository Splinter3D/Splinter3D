#include "stroke.hpp"

#include <Poly_Triangulation.hxx>
#include <algorithm>
#include <cmath>
#include <gp_Pnt.hxx>
#include <utility>

namespace geometry::paint
{
    namespace
    {
        using section::Vec3;

        // How many edges go from the middle of the brush to its border: enough to look round.
        constexpr double kFineness = 9.0;
        // How far from the brush an edge is cut, to its length. A point of a
        // triangle is always nearer than 0.289 times its length to one of its
        // edges, so none the brush is in the middle of is missed; and the
        // triangles around get larger little by little.
        constexpr double kReach = 0.3;

        double distanceToSegment(const Vec3& p, const Vec3& a, const Vec3& b)
        {
            const Vec3   along  = b - a;
            const double length = dot(along, along);
            const double share  = length > 0.0 ? std::clamp(dot(p - a, along) / length, 0.0, 1.0) : 0.0;
            return section::length(a + along * share - p);
        }

        std::array<double, 3> toArray(const Vec3& p)
        {
            return {p.x, p.y, p.z};
        }

        Vec3 toVec3(const std::array<double, 3>& p)
        {
            return {p[0], p[1], p[2]};
        }

        bool isCornerOf(const auto& triangle, const Vec3& point)
        {
            return std::ranges::any_of(triangle, [&](const auto& corner) { return toVec3(corner) == point; });
        }
    } // namespace

    Stroke::Stroke(occt::Shape shape, std::shared_ptr<const occt::MeshPickIndex> index, double radius)
        : shape_(std::move(shape))
        , index_(std::move(index))
        , radius_(radius)
        , finest_(radius / kFineness)
        , own_(static_cast<std::uint32_t>(shape_.mesh()->NbNodes()))
    { }

    Vec3 Stroke::at(std::uint32_t node) const
    {
        if (node >= own_)
            return nodes_[node - own_];
        const gp_Pnt point = shape_.mesh()->Node(static_cast<int>(node) + 1);
        return {point.X(), point.Y(), point.Z()};
    }

    Stroke::Corners Stroke::cornersOf(const Nodes& nodes) const
    {
        return {at(nodes[0]), at(nodes[1]), at(nodes[2])};
    }

    Stroke::Nodes Stroke::nodesOf(std::uint32_t triangle) const
    {
        int a = 0;
        int b = 0;
        int c = 0;
        shape_.mesh()->Triangle(static_cast<int>(triangle) + 1).Get(a, b, c);
        return {static_cast<std::uint32_t>(a - 1), static_cast<std::uint32_t>(b - 1), static_cast<std::uint32_t>(c - 1)};
    }

    std::uint32_t Stroke::middleOf(std::uint32_t a, std::uint32_t b)
    {
        const std::uint64_t edge  = (std::uint64_t{std::min(a, b)} << 32U) | std::max(a, b);
        const auto [known, isNew] = middles_.try_emplace(edge, own_ + static_cast<std::uint32_t>(nodes_.size()));
        if (isNew)
        {
            Vec3 middle = (at(a) + at(b)) * 0.5;
            if (shape_.precision() == occt::Shape::Precision::Single) // as it will be stored
                middle = {static_cast<double>(static_cast<float>(middle.x)), static_cast<double>(static_cast<float>(middle.y)), static_cast<double>(static_cast<float>(middle.z))};
            nodes_.push_back(middle);
        }
        return known->second;
    }

    bool Stroke::isCut(const Vec3& a, const Vec3& b, const Vec3& center) const
    {
        const double length = section::length(b - a);
        if (length <= finest_ || distanceToSegment(center, a, b) >= radius_ + kReach * length)
            return false;
        return section::length(a - center) > radius_ || section::length(b - center) > radius_; // all in the ball otherwise
    }

    std::vector<std::uint32_t> Stroke::reached(const Vec3& center) const
    {
        std::vector<std::uint32_t>        triangles;
        std::unordered_set<std::uint32_t> known;
        const auto                        add = [&](std::uint32_t triangle) {
            if (known.insert(triangle).second)
                triangles.push_back(triangle);
        };
        index_->visitNear(toArray(center), radius_, add);
        // Near rather than at its middle: boxes are in single precision.
        const auto addAcross = [&](const Vec3& a, const Vec3& b) {
            index_->visitNear(toArray((a + b) * 0.5), 1e-6 * section::length(b - a), [&](std::uint32_t other) {
                const auto of = index_->cornersOf(other);
                if (isCornerOf(of, a) && isCornerOf(of, b))
                    add(other);
            });
        };
        // Those across an edge that is cut are cut too, and so on.
        std::size_t next = 0;
        while (next < triangles.size())
        {
            const Corners corners = cornersOf(nodesOf(triangles[next++]));
            for (std::size_t side = 0; side < 3; ++side)
                if (isCut(corners[side], corners[(side + 1) % 3], center))
                    addAcross(corners[side], corners[(side + 1) % 3]);
        }
        return triangles;
    }

    void Stroke::cut(const Piece& whole, const Vec3& center, std::vector<Piece>& pieces)
    {
        std::vector<Piece> left{whole};
        while (!left.empty())
        {
            const Piece piece = left.back();
            left.pop_back();
            // The longest edge first: triangles stay as well shaped as they were.
            const Corners corners = cornersOf(piece.nodes);
            double        longest = 0.0;
            std::size_t   side    = 3;
            for (std::size_t i = 0; i < 3; ++i)
                if (const double length = section::length(corners[(i + 1) % 3] - corners[i]); length > longest && isCut(corners[i], corners[(i + 1) % 3], center))
                {
                    longest = length;
                    side    = i;
                }
            if (side == 3)
            {
                pieces.push_back(piece);
                continue;
            }
            const std::uint32_t a      = piece.nodes[side];
            const std::uint32_t b      = piece.nodes[(side + 1) % 3];
            const std::uint32_t c      = piece.nodes[(side + 2) % 3];
            const std::uint32_t middle = middleOf(a, b);
            left.push_back({{middle, b, c}, piece.isCovered});
            left.push_back({{a, middle, c}, piece.isCovered}); // the next one
        }
    }

    std::vector<Stroke::Corners> Stroke::dab(const Vec3& center, const Vec3& towardsEye)
    {
        const auto isUnder = [&](const Corners& corners) {
            const Vec3 middle = (corners[0] + corners[1] + corners[2]) * (1.0 / 3.0);
            return section::length(middle - center) <= radius_ && dot(cross(corners[1] - corners[0], corners[2] - corners[0]), towardsEye) > 0.0;
        };
        std::vector<Corners> fresh;
        for (const std::uint32_t triangle : reached(center))
        {
            const Nodes        nodes = nodesOf(triangle);
            auto               known = pieces_.find(triangle);
            std::vector<Piece> pieces;
            if (known != pieces_.end())
                for (const Piece& piece : known->second)
                    cut(piece, center, pieces);
            else
                cut({nodes, covered_.contains(triangle)}, center, pieces);

            const bool isWhole = known == pieces_.end() && pieces.size() == 1;
            for (Piece& piece : pieces)
                if (const Corners corners = cornersOf(piece.nodes); !piece.isCovered && isUnder(corners))
                {
                    piece.isCovered = true;
                    fresh.push_back(corners);
                    if (isWhole)
                        covered_.insert(triangle);
                }
            if (!isWhole)
            {
                covered_.erase(triangle);
                pieces_[triangle] = std::move(pieces);
            }
        }
        return fresh;
    }

    Stroke::Result Stroke::take(const occt::ParallelFor& parallelFor) const
    {
        Result result{shape_, {}, {covered_.begin(), covered_.end()}};
        if (pieces_.empty())
            return result;

        const auto  mesh      = shape_.mesh();
        const auto  triangles = static_cast<std::uint32_t>(mesh->NbTriangles());
        std::size_t added     = 0;
        for (const auto& [triangle, pieces] : pieces_)
            added += pieces.size() - 1;

        const occ::handle<Poly_Triangulation> copy = new Poly_Triangulation();
        copy->SetDoublePrecision(mesh->IsDoublePrecision());
        copy->ResizeNodes(static_cast<int>(own_ + nodes_.size()), false);
        copy->ResizeTriangles(static_cast<int>(triangles + added), false);
        constexpr std::uint32_t kChunk  = 1U << 16U;
        const auto              inParts = [&](std::uint32_t count, const auto& body) {
            occt::runParallel(parallelFor, 0, (count + kChunk - 1) / kChunk, [&](std::size_t chunk) {
                const auto begin = static_cast<std::uint32_t>(chunk) * kChunk;
                for (std::uint32_t i = begin; i < std::min(count, begin + kChunk); ++i)
                    body(static_cast<int>(i) + 1);
            });
        };
        inParts(own_, [&](int i) { copy->SetNode(i, mesh->Node(i)); });
        inParts(triangles, [&](int i) { copy->SetTriangle(i, mesh->Triangle(i)); });
        for (std::size_t i = 0; i < nodes_.size(); ++i)
            copy->SetNode(static_cast<int>(own_ + i) + 1, {nodes_[i].x, nodes_[i].y, nodes_[i].z});

        // The first piece of each takes its place, the others go last.
        result.added.reserve(added);
        for (const auto& [triangle, pieces] : pieces_)
            for (std::size_t i = 0; i < pieces.size(); ++i)
            {
                const auto& nodes = pieces[i].nodes;
                const auto  place = i == 0 ? triangle : triangles + static_cast<std::uint32_t>(result.added.size());
                if (i > 0)
                    result.added.push_back(triangle);
                copy->SetTriangle(static_cast<int>(place) + 1, {static_cast<int>(nodes[0]) + 1, static_cast<int>(nodes[1]) + 1, static_cast<int>(nodes[2]) + 1});
                if (pieces[i].isCovered)
                    result.covered.push_back(place);
            }
        result.shape = occt::Shape::fromMesh(copy);
        return result;
    }
} // namespace geometry::paint
