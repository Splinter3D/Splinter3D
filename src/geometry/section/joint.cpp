#include "geometry/section/joint.hpp"

#include "geometry/section/joints/arrange.hpp"
#include "geometry/section/joints/automatic_joint.hpp"
#include "geometry/section/joints/dovetail_joint.hpp"
#include "geometry/section/joints/dowel_joint.hpp"
#include "geometry/section/joints/magnet_joint.hpp"
#include "geometry/section/joints/peg_joint.hpp"
#include "geometry/section/joints/tenon_joint.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace geometry::section
{
    std::span<const JointType* const> jointTypes()
    {
        // A new joint type is added here, and nowhere else in geometry/.
        static const PegJoint                        pegs;
        static const TenonJoint                      tenons;
        static const DovetailJoint                   dovetails;
        static const DowelJoint                      dowels;
        static const MagnetJoint                     magnets;
        static const AutomaticJoint                  automatic(pegs, tenons, dovetails, dowels);
        static const std::array<const JointType*, 6> types{&pegs, &tenons, &dovetails, &dowels, &magnets, &automatic};
        return types;
    }

    std::vector<std::vector<Joint>> JointType::designTogether(std::span<const Contact> contacts, const JointSettings& settings, const Monitor& monitor) const
    {
        // Contacts of one cut share no material.
        std::vector<std::vector<Joint>> joints(contacts.size());
        monitor.forEach(contacts.size(), [&](std::size_t i) { joints[i] = design(contacts[i], settings); });
        return joints;
    }

    const JointType* findJointType(std::string_view id)
    {
        const auto types = jointTypes();
        const auto it    = std::ranges::find_if(types, [&](const JointType* type) { return type->id() == id; });
        return it == types.end() ? nullptr : *it;
    }

    double preferredJointSize(double area, const JointSettings& settings)
    {
        // A fifth of the section's width: room for two, and as much material around as in them.
        return std::clamp(0.2 * std::sqrt(std::max(area, 0.0) * settings.reinforcement), settings.minSize, settings.maxSize);
    }

    std::vector<Vec2> roundedSquare(const Vec2& center, double half, double corner, int segments)
    {
        return roundedRectangle(center, {1.0, 0.0}, half, half, corner, segments);
    }

    std::vector<Vec2> roundedRectangle(const Vec2& center, const Vec2& along, double halfLength, double halfWidth, double corner, int segments)
    {
        const Vec2        across{-along.y, along.x};
        const int         perCorner = std::max(segments / 4, 2);
        std::vector<Vec2> outline;
        outline.reserve(static_cast<std::size_t>(perCorner) * 4);
        for (int side = 0; side < 4; ++side)
        {
            // Which corner: (+, +), (-, +), (-, -), (+, -).
            const double x = side == 0 || side == 3 ? halfLength - corner : corner - halfLength;
            const double y = side < 2 ? halfWidth - corner : corner - halfWidth;
            for (int i = 0; i < perCorner; ++i)
            {
                const double angle = (static_cast<double>(side) + (static_cast<double>(i) + 0.5) / static_cast<double>(perCorner)) * std::numbers::pi / 2.0;
                outline.push_back(center + along * (x + corner * std::cos(angle)) + across * (y + corner * std::sin(angle)));
            }
        }
        return outline;
    }

    Loft loftOn(const Joint& joint, Side side)
    {
        const bool hasPlug = (side == Side::Below) != joint.pointsDown;
        Loft       loft    = hasPlug ? joint.plug : joint.socket;
        // Drawn going up: turned over to go down, the outlines are the same and the heights opposite.
        if (joint.pointsDown)
            for (auto& ring : loft)
                ring.height = -ring.height;
        return loft;
    }

    Mesh meshOf(const LoosePiece& piece)
    {
        const double radius = piece.diameter / 2.0;
        // Chamfered at both ends to find its holes. Magnets have none.
        const double tip     = piece.kind == LoosePiece::Kind::Magnet ? 0.0 : std::min(0.1 * piece.diameter, 1.0);
        const auto   outline = [&](double grown) {
            if (piece.square)
                return roundOrKeyed({}, radius, grown, true);
            // A dowel has eight sides: it lies on one, and prints without support. A magnet is round.
            const int         sides = piece.kind == LoosePiece::Kind::Magnet ? 48 : 8;
            std::vector<Vec2> ring;
            for (int i = 0; i < sides; ++i)
            {
                const double angle = (static_cast<double>(i) + 0.5) * 2.0 * std::numbers::pi / static_cast<double>(sides);
                ring.push_back({(radius + grown) * std::cos(angle), (radius + grown) * std::sin(angle)});
            }
            return ring;
        };
        const double      half = piece.length / 2.0;
        std::vector<Ring> rings{{outline(-tip), -half}, {outline(-tip), half}};
        if (tip > 0.0)
            rings.insert(rings.begin() + 1, {Ring{outline(0.0), tip - half}, Ring{outline(0.0), half - tip}});

        Mesh       mesh;
        const auto count = static_cast<std::uint32_t>(rings.front().outline.size());
        for (const auto& ring : rings)
            for (const auto& p : ring.outline)
                mesh.vertices.push_back({p.x, p.y, ring.height});
        for (std::uint32_t r = 0; r + 1 < rings.size(); ++r)
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const std::uint32_t a = r * count + i;
                const std::uint32_t b = r * count + (i + 1) % count;
                mesh.triangles.push_back({{a, b, b + count}, kPlugSurface, 0});
                mesh.triangles.push_back({{a, b + count, a + count}, kPlugSurface, 0});
            }
        const auto last = static_cast<std::uint32_t>(rings.size() - 1) * count;
        for (std::uint32_t i = 1; i + 1 < count; ++i) // both ends are convex
        {
            mesh.triangles.push_back({{0, i + 1, i}, kPlugSurface, 0});
            mesh.triangles.push_back({{last, last + i, last + i + 1}, kPlugSurface, 0});
        }
        return mesh;
    }

    JointBoxes boxesOf(const Joint& joint, const Plane& plane)
    {
        const Basis basis = plane.basis();
        const auto  box   = [&](double from, double to) {
            Box3 result;
            for (const double x : {-joint.room.radius, joint.room.radius})
                for (const double y : {-joint.room.radius, joint.room.radius})
                    for (const double height : {from, to})
                        result.add(to3d(basis, plane.offset, {joint.position.x + x, joint.position.y + y}, height));
            return result;
        };
        const double below = joint.pointsDown ? joint.room.depthOther : joint.room.depthRoot;
        const double above = joint.pointsDown ? joint.room.depthRoot : joint.room.depthOther;
        return {box(-below, 0.0), box(0.0, above)};
    }
} // namespace geometry::section
