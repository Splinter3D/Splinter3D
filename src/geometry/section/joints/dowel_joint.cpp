#include "geometry/section/joints/dowel_joint.hpp"

#include "geometry/section/joints/arrange.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <numbers>

namespace geometry::section
{
    namespace
    {
        constexpr std::array<double, 6> kDiameters{12.0, 10.0, 8.0, 6.0, 5.0, 4.0};

        // Those that suit a size, largest first; the size itself if the settings allow none of them.
        std::vector<double> diametersFor(double size, const JointSettings& settings)
        {
            std::vector<double> found;
            std::ranges::copy_if(kDiameters, std::back_inserter(found), [&](double diameter) {
                return diameter <= std::min(1.2 * size, settings.maxSize) && diameter >= settings.minSize;
            });
            if (found.empty())
                found.push_back(std::clamp(size, settings.minSize, settings.maxSize));
            return found;
        }

        // Every length of the hole for a dowel of a given diameter, mm.
        struct Proportions
        {
            double radius; // of the dowel
            double half;   // half its length: what goes into each part
            double mouth;  // height and width of the chamfer at the entrance of the hole
            double end;    // depth of the hole
            double wall;   // solid material around and beyond it

            static Proportions of(double diameter, const JointSettings& settings)
            {
                const double half = std::max(1.25 * diameter, 5.0);
                return {.radius = diameter / 2.0, .half = half, .mouth = 0.4, .end = half + 0.4, .wall = std::max(0.3 * diameter, settings.minWall)};
            }

            [[nodiscard]] JointRoom room(const JointSettings& settings) const
            {
                return {.radius = radius + mouth + settings.clearance + wall, .depthRoot = end + wall, .depthOther = end + wall};
            }
        };

        Joint makeDowel(const Vec2& at, double diameter, bool square, const JointSettings& settings)
        {
            const auto   p    = Proportions::of(diameter, settings);
            const double gap  = settings.clearance;
            const auto   hole = [&](double way) { // up or down
                return Loft{{roundOrKeyed(at, p.radius, gap + p.mouth, square), 0.0},
                            {roundOrKeyed(at, p.radius, gap, square), way * p.mouth},
                            {roundOrKeyed(at, p.radius, gap, square), way * p.end}};
            };
            Joint joint;
            joint.position = at;
            joint.size     = diameter;
            joint.room     = p.room(settings);
            joint.plug     = hole(-1.0);
            joint.socket   = hole(1.0);
            joint.loose    = LoosePiece{.kind = LoosePiece::Kind::Dowel, .diameter = diameter, .length = 2.0 * p.half, .square = square};
            // What is left of the circle once it has eight sides, or four.
            joint.strength = (square ? 2.0 : 2.0 * std::numbers::sqrt2) * p.radius * p.radius;
            return joint;
        }
    } // namespace

    std::string_view DowelJoint::id() const noexcept
    {
        return "dowels";
    }

    double DowelJoint::reach(const JointSettings& /*settings*/) const
    {
        return 0.0;
    }

    JointRoom DowelJoint::room(double size, const JointSettings& settings) const
    {
        return Proportions::of(diametersFor(size, settings).front(), settings).room(settings);
    }

    std::vector<Joint> DowelJoint::design(const Contact& contact, const JointSettings& settings) const
    {
        const auto diameters = diametersFor(preferredJointSize(contact.area, settings), settings);
        return arrangeRound(contact,
                            {.sizes    = diameters,
                             .coverage = kCoverage * settings.reinforcement,
                             .most     = mostWith(kMaxCount, settings),
                             .room     = [&](double diameter) { return Proportions::of(diameter, settings).room(settings); },
                             .make     = [&](const Vec2& at, double diameter, bool alone) { return makeDowel(at, diameter, alone, settings); }},
                            false);
    }
} // namespace geometry::section
