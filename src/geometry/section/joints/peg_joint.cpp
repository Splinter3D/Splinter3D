#include "geometry/section/joints/peg_joint.hpp"

#include "geometry/section/joints/arrange.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace geometry::section
{
    namespace
    {
        // Every length of a peg of a given diameter, mm.
        struct Proportions
        {
            double radius;
            double length;    // of the peg
            double foot;      // height and width of the cone at its base
            double tip;       // height and width of the chamfer at its end
            double wall;      // solid material around the hole and beyond its end
            double bottomGap; // between the end of the peg and that of the hole: glue, dust

            static Proportions of(double diameter, const JointSettings& settings)
            {
                return {.radius    = diameter / 2.0,
                        .length    = std::max(1.25 * diameter, 4.0),
                        .foot      = std::min(0.12 * diameter, 1.0),
                        .tip       = std::min(0.15 * diameter, 1.5),
                        .wall      = std::max(0.3 * diameter, settings.minWall),
                        .bottomGap = 0.5};
            }

            // Under the peg, enough to hold it: as deep as it is wide on each side.
            [[nodiscard]] JointRoom room(const JointSettings& settings) const
            {
                return {.radius     = radius + foot + settings.clearance + wall, // the hole is widest at the cut
                        .depthRoot  = std::max(wall, radius),
                        .depthOther = length + bottomGap + wall};
            }
        };

        Joint makePeg(const Vec2& at, double diameter, bool keyed, bool pointsDown, const JointSettings& settings)
        {
            const auto   p   = Proportions::of(diameter, settings);
            const double gap = settings.clearance;
            const auto   end = p.length + p.bottomGap;

            Joint joint;
            joint.position   = at;
            joint.size       = diameter;
            joint.length     = p.length;
            joint.strength   = std::numbers::pi * p.radius * p.radius;
            joint.room       = p.room(settings);
            joint.pointsDown = pointsDown;
            joint.plug       = {{roundOrKeyed(at, p.radius, p.foot, keyed), 0.0},
                                {roundOrKeyed(at, p.radius, 0.0, keyed), p.foot},
                                {roundOrKeyed(at, p.radius, 0.0, keyed), p.length - p.tip},
                                {roundOrKeyed(at, p.radius, -p.tip, keyed), p.length}};
            joint.socket     = {{roundOrKeyed(at, p.radius, p.foot + gap, keyed), 0.0},
                                {roundOrKeyed(at, p.radius, gap, keyed), p.foot},
                                {roundOrKeyed(at, p.radius, gap, keyed), end - p.tip},
                                {roundOrKeyed(at, p.radius, gap - p.tip, keyed), end}};
            return joint;
        }

        // The pegs of one contact pointing one way.
        std::vector<Joint> pegsOn(const Contact& contact, const PegJoint& type, bool pointsDown, const JointSettings& settings)
        {
            const auto sizes = sizesDown(preferredJointSize(contact.area, settings), settings.minSize);
            return arrangeRound(contact,
                                {.sizes    = sizes,
                                 .coverage = PegJoint::kCoverage * settings.reinforcement,
                                 .most     = mostWith(PegJoint::kMaxCount, settings),
                                 .room     = [&](double size) { return type.room(size, settings); },
                                 .make     = [&](const Vec2& at, double size, bool alone) { return makePeg(at, size, alone, pointsDown, settings); }},
                                pointsDown);
        }
    } // namespace

    std::string_view PegJoint::id() const noexcept
    {
        return "pegs";
    }

    double PegJoint::reach(const JointSettings& settings) const
    {
        return Proportions::of(settings.maxSize, settings).length;
    }

    JointRoom PegJoint::room(double size, const JointSettings& settings) const
    {
        return Proportions::of(size, settings).room(settings);
    }

    std::vector<Joint> PegJoint::design(const Contact& contact, const JointSettings& settings) const
    {
        // Pegs go up, unless there is clearly more room for them the other
        // way: with every cut alike, the parts of a stack each lie on their
        // holes with their pegs up.
        auto up = pegsOn(contact, *this, false, settings);
        if (!contact.mayPointDown || (up.size() >= 2 && up.front().size >= preferredJointSize(contact.area, settings) * 0.999))
            return up;
        auto down = pegsOn(contact, *this, true, settings);
        return worth(down) > 1.5 * worth(up) ? down : up;
    }
} // namespace geometry::section
