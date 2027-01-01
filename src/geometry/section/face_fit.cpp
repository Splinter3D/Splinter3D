#include "geometry/section/face_fit.hpp"

#include "geometry/section/parallel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
#include <tuple>
#include <utility>

namespace geometry::section
{
    namespace
    {
        // Triangles of one plane, and which of them touch.
        class Patch
        {
          public:
            Patch(const Mesh& mesh, std::vector<std::uint32_t> triangles, double tolerance)
                : mesh_(&mesh)
                , triangles_(std::move(triangles))
                , corners_(triangles_.size())
            {
                // By place, not by number: those of an STL file share none.
                std::map<std::tuple<std::int64_t, std::int64_t, std::int64_t>, std::uint32_t> numbers;
                const auto                                                                    rounded = [&](double x) { return static_cast<std::int64_t>(std::llround(x / tolerance)); };
                for (std::size_t t = 0; t < triangles_.size(); ++t)
                    for (std::size_t c = 0; c < 3; ++c)
                    {
                        const Vec3& p  = mesh.vertices[mesh.triangles[triangles_[t]].v[c]];
                        corners_[t][c] = numbers.emplace(std::tuple{rounded(p.x), rounded(p.y), rounded(p.z)}, static_cast<std::uint32_t>(numbers.size())).first->second;
                    }
                for (std::uint32_t t = 0; t < triangles_.size(); ++t)
                    for (std::size_t c = 0; c < 3; ++c)
                        edges_[std::minmax(corners_[t][c], corners_[t][(c + 1) % 3])].push_back(t);
            }

            // Those connected to one of them through edges.
            [[nodiscard]] std::vector<char> around(std::uint32_t first) const
            {
                std::vector<char>          isIn(triangles_.size(), 0);
                std::vector<std::uint32_t> next{first};
                isIn[first] = 1;
                while (!next.empty())
                {
                    const std::uint32_t t = next.back();
                    next.pop_back();
                    for (std::size_t c = 0; c < 3; ++c)
                        std::ranges::copy_if(edges_.at(std::minmax(corners_[t][c], corners_[t][(c + 1) % 3])), std::back_inserter(next),
                                             [&](std::uint32_t other) { return std::exchange(isIn[other], 1) == 0; });
                }
                return isIn;
            }

            [[nodiscard]] std::vector<std::array<Vec3, 2>> rimOf(const std::vector<char>& isIn) const
            {
                std::vector<std::array<Vec3, 2>> rim;
                for (std::uint32_t t = 0; t < triangles_.size(); ++t)
                    for (std::size_t c = 0; c < 3 && isIn[t] != 0; ++c)
                        if (edges_.at(std::minmax(corners_[t][c], corners_[t][(c + 1) % 3])).size() == 1)
                        {
                            const Triangle& triangle = mesh_->triangles[triangles_[t]];
                            rim.push_back({mesh_->vertices[triangle.v[c]], mesh_->vertices[triangle.v[(c + 1) % 3]]});
                        }
                return rim;
            }

            [[nodiscard]] std::array<Vec3, 3> cornersOf(std::uint32_t t) const
            {
                return mesh_->corners(mesh_->triangles[triangles_[t]]);
            }

            [[nodiscard]] std::uint32_t size() const noexcept
            {
                return static_cast<std::uint32_t>(triangles_.size());
            }

          private:
            const Mesh*                                                                   mesh_;
            std::vector<std::uint32_t>                                                    triangles_;
            std::vector<std::array<std::uint32_t, 3>>                                     corners_;
            std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::uint32_t>> edges_;
        };

        // How far a point of a triangle's plane is from it, about.
        double distanceTo(const std::array<Vec3, 3>& c, const Vec3& p, const Vec3& normal)
        {
            double distance = 0.0;
            for (std::size_t i = 0; i < 3; ++i)
            {
                const Vec3 side = c[(i + 1) % 3] - c[i];
                distance        = std::max(distance, -dot(normalized(cross(normal, side)), p - c[i]));
            }
            return distance;
        }

        // Points all along the rim, seen along the normal.
        std::vector<Vec2> alongRim(const FlatFace& face, const Basis& basis)
        {
            constexpr double kPoints = 240.0;
            double           total   = 0.0;
            for (const auto& [from, to] : face.rim)
                total += length(to - from);
            std::vector<Vec2> points;
            double            next = 0.0; // how far the next point is, from the start of the edge
            for (const auto& [from, to] : face.rim)
            {
                const double side = length(to - from);
                for (; next < side; next += total / kPoints)
                {
                    const Vec3 p = from + (to - from) * (next / side) - face.center;
                    points.push_back({dot(basis.u, p), dot(basis.v, p)});
                }
                next -= side;
            }
            return points;
        }

        Vec2 turned(const Vec2& p, double angle)
        {
            return {p.x * std::cos(angle) - p.y * std::sin(angle), p.x * std::sin(angle) + p.y * std::cos(angle)};
        }

        // How far points turned that much are from others, on average.
        double awayFrom(const std::vector<Vec2>& points, const std::vector<Vec2>& others, double angle)
        {
            double sum = 0.0;
            for (const Vec2& point : points)
            {
                const Vec2 p = turned(point, angle);
                sum += std::sqrt(std::accumulate(others.begin(), others.end(), std::numeric_limits<double>::infinity(),
                                                 [&](double nearest, const Vec2& other) { return std::min(nearest, dot(other - p, other - p)); }));
            }
            return sum / static_cast<double>(points.size());
        }

        // The angle that much more that makes the longest side of one along a side of the other, if one nearly is.
        double alongSides(const FlatFace& moving, const FlatFace& still, const Basis& basis, double angle)
        {
            constexpr double kClose = 3.0 * std::numbers::pi / 180.0;
            const auto       way    = [&](const std::array<Vec3, 2>& edge) { return Vec2{dot(basis.u, edge[1] - edge[0]), dot(basis.v, edge[1] - edge[0])}; };
            const auto       longer = [](const std::array<Vec3, 2>& a, const std::array<Vec3, 2>& b) { return length(a[1] - a[0]) < length(b[1] - b[0]); };
            const Vec2       side   = turned(way(*std::ranges::max_element(moving.rim, longer)), angle);
            const double     least  = 0.25 * length(way(*std::ranges::max_element(still.rim, longer)));
            double           best   = kClose;
            for (const auto& edge : still.rim)
            {
                const Vec2 other = way(edge);
                if (length(other) < least)
                    continue;
                // Sides go the other way around, seen from the other side: lines only count.
                const double off = std::atan(cross(side, other) / (std::abs(dot(side, other)) + 1e-12)) * (dot(side, other) < 0.0 ? -1.0 : 1.0);
                if (std::abs(off) < std::abs(best))
                    best = off;
            }
            return std::abs(best) < kClose ? best : 0.0;
        }

        // How far to turn a side against another for their outlines to match; nothing if they are not alike.
        std::optional<double> matchingTurn(const FlatFace& moving, const FlatFace& still, const Basis& basis)
        {
            constexpr double kAlike = 0.02; // of their size
            constexpr int    kTries = 180;
            if (moving.rim.empty() || still.rim.empty() || std::abs(moving.area - still.area) > 0.1 * still.area)
                return std::nullopt;
            const auto points = alongRim(moving, basis);
            const auto others = alongRim(still, basis);
            const auto step   = 2.0 * std::numbers::pi / kTries;
            double     best   = 0.0;
            double     least  = awayFrom(points, others, 0.0);
            for (int i = 1; i < kTries; ++i)
            {
                const int    steps = (i + 1) / 2; // the smallest first, both ways
                const double angle = i % 2 == 0 ? step * steps : -step * steps;
                if (const double away = awayFrom(points, others, angle); away < 0.9 * least)
                {
                    least = away;
                    best  = angle;
                }
            }
            for (double reach = step / 2.0; reach > 1e-4; reach /= 2.0)
                for (const double angle : {best - reach, best + reach})
                    if (const double away = awayFrom(points, others, angle); away < least)
                    {
                        least = away;
                        best  = angle;
                    }
            if (least > kAlike * std::sqrt(still.area))
                return std::nullopt;
            return best + alongSides(moving, still, basis, best);
        }
    } // namespace

    Rotation turnOnto(const Vec3& from, const Vec3& to)
    {
        const double cosine = dot(from, to);
        Vec3         axis   = cross(from, to);
        if (const double sine = length(axis); sine > 1e-12)
            return turnAround({}, axis * (1.0 / sine), std::atan2(sine, cosine)).rotation;
        if (cosine > 0.0)
            return {};
        axis = Basis::around(from).u; // half a turn: around anything across it
        return turnAround({}, axis, std::numbers::pi).rotation;
    }

    Placement turnAround(const Vec3& at, const Vec3& axis, double angle)
    {
        const double   c = std::cos(angle);
        const double   s = std::sin(angle);
        const auto     k = axis * (1.0 - c);
        const Rotation rotation{{Vec3{c + axis.x * k.x, axis.x * k.y - axis.z * s, axis.x * k.z + axis.y * s},
                                 Vec3{axis.y * k.x + axis.z * s, c + axis.y * k.y, axis.y * k.z - axis.x * s},
                                 Vec3{axis.z * k.x - axis.y * s, axis.z * k.y + axis.x * s, c + axis.z * k.z}}};
        return {rotation, at - rotation * at};
    }

    FlatFace flatFaceAt(const Mesh& mesh, const Vec3& at, const Vec3& normal, Extent extent, const Monitor& monitor)
    {
        const double flat  = 1e-5 * length(bounds(mesh, monitor).size()) + 1e-4; // mm
        const auto   found = gather(
            monitor, mesh.triangles.size(), std::vector<std::uint32_t>{},
            [&](std::vector<std::uint32_t>& on, std::size_t i) {
                constexpr double kAlong = 0.9999;
                const auto       c      = mesh.corners(mesh.triangles[i]);
                if (std::ranges::any_of(c, [&](const Vec3& p) { return std::abs(dot(normal, p - at)) > flat; }))
                    return;
                if (dot(normalized(cross(c[1] - c[0], c[2] - c[0])), normal) > kAlong)
                    on.push_back(static_cast<std::uint32_t>(i));
            },
            [](std::vector<std::uint32_t>& all, const std::vector<std::uint32_t>& more) { all.insert(all.end(), more.begin(), more.end()); });
        FlatFace face{.center = at, .normal = normal, .area = 0.0, .rim = {}};
        if (found.empty())
            return face;
        const Patch   patch(mesh, found, flat);
        std::uint32_t nearest  = 0;
        double        distance = std::numeric_limits<double>::infinity();
        for (std::uint32_t t = 0; t < patch.size(); ++t)
            if (const double away = distanceTo(patch.cornersOf(t), at, normal); away < distance)
            {
                distance = away;
                nearest  = t;
            }
        const auto isIn = extent == Extent::Plane ? std::vector<char>(patch.size(), 1) : patch.around(nearest);
        Vec3       sum;
        for (std::uint32_t t = 0; t < patch.size(); ++t)
            if (isIn[t] != 0)
            {
                const auto   c    = patch.cornersOf(t);
                const double area = 0.5 * length(cross(c[1] - c[0], c[2] - c[0]));
                face.area += area;
                sum = sum + (c[0] + c[1] + c[2]) * (area / 3.0);
            }
        if (face.area > 0.0)
            face.center = sum * (1.0 / face.area);
        face.rim = patch.rimOf(isIn);
        return face;
    }

    FlatFace moved(FlatFace face, const Placement& how)
    {
        face.center = how(face.center);
        face.normal = how.rotation * face.normal;
        for (auto& edge : face.rim)
            edge = {how(edge[0]), how(edge[1])};
        return face;
    }

    std::optional<Placement> faceOver(const FlatFace& moving, const FlatFace& still)
    {
        const Placement over  = faceAgainst(moving, still, still.center);
        const auto      angle = matchingTurn(moved(moving, over), still, Basis::around(still.normal));
        return angle ? std::optional(turnAround(still.center, still.normal, *angle).after(over)) : std::nullopt;
    }

    Placement faceAgainst(const FlatFace& moving, const FlatFace& still, const Vec3& at)
    {
        const Rotation turn = turnOnto(moving.normal, -still.normal);
        return {turn, at - turn * moving.center};
    }
} // namespace geometry::section
