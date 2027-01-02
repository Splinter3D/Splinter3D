#include "geometry/section/hand_joint.hpp"

#include "geometry/section/joints/arrange.hpp"
#include "geometry/section/parallel.hpp"
#include "geometry/section/solids.hpp"
#include "geometry/section/unite.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <numbers>
#include <utility>
#include <vector>

namespace geometry::section
{
    namespace
    {
        constexpr double kBottomGap = 0.5; // mm between the end of a peg and that of its hole: glue, dust
        constexpr double kOverlap   = 0.5; // mm a hole starts before the surface, for nothing thin to be left
        constexpr double kTouching  = 0.3; // mm: parts that close do touch

        // What is left of a polygon on one side of a height.
        std::vector<Vec3> clipped(const std::vector<Vec3>& polygon, double height, bool above)
        {
            std::vector<Vec3> left;
            for (std::size_t i = 0; i < polygon.size(); ++i)
            {
                const Vec3& a    = polygon[i];
                const Vec3& b    = polygon[(i + 1) % polygon.size()];
                const bool  isIn = (a.z > height) == above;
                if (isIn)
                    left.push_back(a);
                if (isIn != ((b.z > height) == above))
                    left.push_back(a + (b - a) * ((height - a.z) / (b.z - a.z)));
            }
            return left;
        }

        // Whether a flat polygon comes closer to the Z axis than that.
        bool isCloser(const std::vector<Vec3>& polygon, double radius)
        {
            bool isLeft  = true;
            bool isRight = true; // of every side: then the axis goes through it
            for (std::size_t i = 0; i < polygon.size(); ++i)
            {
                const Vec2   a{polygon[i].x, polygon[i].y};
                const Vec2   b{polygon[(i + 1) % polygon.size()].x, polygon[(i + 1) % polygon.size()].y};
                const Vec2   side  = b - a;
                const double along = dot(side, side) > 0.0 ? std::clamp(-dot(a, side) / dot(side, side), 0.0, 1.0) : 0.0;
                const Vec2   p     = a + side * along;
                if (dot(p, p) < radius * radius)
                    return true;
                isLeft  = isLeft && cross(side, a * -1.0) >= 0.0;
                isRight = isRight && cross(side, a * -1.0) <= 0.0;
            }
            return !polygon.empty() && isLeft != isRight;
        }

        // How many times a surface goes around a point: the solid angle it is seen under (Van Oosterom and Strackee).
        double turnsAround(const Mesh& mesh, const Vec3& p, const Monitor& monitor)
        {
            const double sum = gather(
                monitor, mesh.triangles.size(), 0.0,
                [&](double& angle, std::size_t i) {
                    const auto   c = mesh.corners(mesh.triangles[i]);
                    const Vec3   a = c[0] - p;
                    const Vec3   b = c[1] - p;
                    const Vec3   d = c[2] - p;
                    const double l = length(a) * length(b) * length(d) + dot(a, b) * length(d) + dot(b, d) * length(a) + dot(d, a) * length(b);
                    angle += 2.0 * std::atan2(dot(a, cross(b, d)), l);
                },
                [](double& all, double more) { all += more; });
            return sum / (4.0 * std::numbers::pi);
        }

        // Something as wide all along, narrower at its end if it is to go in easily.
        struct Rod
        {
            double grown = 0.0; // than the joint's size, all around
            double from  = 0.0;
            double to    = 0.0;
            double tip   = 0.0; // how much of its end is narrower, and by how much
        };

        Mesh meshOf(const HandJoint& joint, const Rod& rod, const Vec3& at, const Vec3& way)
        {
            const auto& [grown, from, to, tip] = rod;

            const bool   isSquare = joint.kind == HandJointKind::SquarePeg;
            const double radius   = joint.size / 2.0;
            Loft         loft{{roundOrKeyed({}, radius, grown, isSquare), from}};
            if (tip > 0.0)
                loft.push_back({roundOrKeyed({}, radius, grown, isSquare), to - tip});
            loft.push_back({roundOrKeyed({}, radius, grown - tip, isSquare), to});
            return geometry::section::meshOf(loft, at, way);
        }

        std::vector<Mesh> pairOf(const Mesh& a, Mesh b)
        {
            std::vector<Mesh> both;
            both.push_back(a);
            both.push_back(std::move(b));
            return both;
        }
    } // namespace

    bool isSolidAround(const Mesh& mesh, const Vec3& at, const Vec3& way, const Reach& reach, const Monitor& monitor)
    {
        const auto& [radius, from, to] = reach;
        const Basis basis              = Basis::around(way);
        const bool  isCut              = gather(
            monitor, mesh.triangles.size(), false,
            [&](bool& found, std::size_t i) {
                if (found)
                    return;
                std::vector<Vec3> polygon;
                std::ranges::transform(mesh.corners(mesh.triangles[i]), std::back_inserter(polygon), [&](const Vec3& corner) {
                    const Vec3 p = corner - at;
                    return Vec3{dot(basis.u, p), dot(basis.v, p), dot(basis.n, p)};
                });
                const auto [low, high] = std::ranges::minmax(polygon, {}, &Vec3::z);
                if (high.z > from && low.z < to)
                    found = isCloser(clipped(clipped(polygon, from, true), to, false), radius);
            },
            [](bool& found, bool other) { found = found || other; });
        return !isCut && turnsAround(mesh, at + basis.n * (0.5 * (from + to)), monitor) > 0.5;
    }

    std::optional<HandJoined> joinByHand(const Mesh& first, const Mesh& second, const HandJoint& joint, const Vec3& at, const Vec3& normal, const Monitor& monitor)
    {
        const bool   isPeg  = joint.kind == HandJointKind::Peg || joint.kind == HandJointKind::SquarePeg;
        const double radius = joint.size / 2.0;
        const double gap    = joint.kind == HandJointKind::Magnet ? joint.clearance / 2.0 : joint.clearance;
        const double depth  = joint.kind == HandJointKind::Magnet ? joint.length + joint.clearance : joint.length + kBottomGap;
        const double root   = std::max(joint.minWall, radius); // what holds a peg
        const double around = radius + gap + joint.minWall;
        const Vec3   back   = -normal;
        const Reach  hole{around, kTouching, depth + joint.minWall};
        if (!isSolidAround(first, at, back, isPeg ? Reach{radius, kTouching, root} : hole, monitor) || !isSolidAround(second, at, normal, hole, monitor))
            return std::nullopt;

        HandJoined result;
        if (isPeg)
            result.first = unite(pairOf(first, meshOf(joint, {0.0, -root, joint.length, std::min(0.15 * joint.size, 1.5)}, at, normal)), monitor.part(0.1, 0.5)).mesh;
        else
            result.first = combine(first, meshOf(joint, {gap, -kOverlap, depth}, at, back), Combination::Without, monitor.part(0.1, 0.5)).mesh;
        result.second = combine(second, meshOf(joint, {gap, -kOverlap, depth}, at, normal), Combination::Without, monitor.part(0.5, 1.0)).mesh;
        if (joint.kind == HandJointKind::Dowel)
            result.dowel = meshOf(joint, {0.0, -joint.length, joint.length}, at, normal);
        return result;
    }
} // namespace geometry::section
