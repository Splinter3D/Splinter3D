#include "geometry/section/joints/magnet_joint.hpp"

#include "geometry/section/joints/arrange.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace geometry::section
{
    namespace
    {
        struct Disc
        {
            double diameter;
            double height;
        };

        // Largest first. These are always offered, whatever the settings' limits: other sizes are hard to find.
        constexpr std::array<Disc, 5> kDiscs{Disc{12.0, 3.0}, Disc{10.0, 3.0}, Disc{8.0, 3.0}, Disc{6.0, 2.0}, Disc{5.0, 2.0}};

        double heightOf(double diameter)
        {
            return std::ranges::find(kDiscs, diameter, &Disc::diameter)->height;
        }

        std::vector<double> diametersFor(double size)
        {
            std::vector<double> found;
            for (const auto& disc : kDiscs)
                if (disc.diameter <= 1.25 * size || &disc == &kDiscs.back())
                    found.push_back(disc.diameter);
            return found;
        }

        // Every length of the pockets for a pair of magnets, mm.
        struct Proportions
        {
            double radius;
            double lower; // depth of the pocket below, where the magnet stands proud
            double upper; // of the one above, which it goes into
            double wall;

            static Proportions of(double diameter, const JointSettings& settings)
            {
                const double height = heightOf(diameter);
                const double proud  = std::min(0.4 * height, 1.0);
                // A little deeper in all, for glue: the parts must touch before the magnets do.
                return {.radius = diameter / 2.0,
                        .lower  = height - proud,
                        .upper  = height + proud + settings.clearance,
                        .wall   = std::max(0.2 * diameter, settings.minWall)};
            }

            [[nodiscard]] JointRoom room(const JointSettings& settings) const
            {
                return {.radius = radius + settings.clearance + wall, .depthRoot = lower + wall, .depthOther = upper + wall};
            }
        };

        Joint makeMagnets(const Vec2& at, double diameter, const JointSettings& settings)
        {
            const auto p       = Proportions::of(diameter, settings);
            const auto outline = roundOrKeyed(at, p.radius, settings.clearance, false);

            Joint joint;
            joint.position = at;
            joint.size     = diameter;
            joint.room     = p.room(settings);
            joint.plug     = {{outline, 0.0}, {outline, -p.lower}};
            joint.socket   = {{outline, 0.0}, {outline, p.upper}};
            joint.loose    = LoosePiece{.kind = LoosePiece::Kind::Magnet, .diameter = diameter, .length = heightOf(diameter), .square = false};
            // About 0.3 N per mm2 for a pair that touches, a hundredth of what printed layers hold.
            joint.strength = 0.01 * std::numbers::pi * p.radius * p.radius;
            return joint;
        }
    } // namespace

    std::string_view MagnetJoint::id() const noexcept
    {
        return "magnets";
    }

    double MagnetJoint::reach(const JointSettings& /*settings*/) const
    {
        return 0.0;
    }

    JointRoom MagnetJoint::room(double size, const JointSettings& settings) const
    {
        return Proportions::of(diametersFor(size).front(), settings).room(settings);
    }

    std::vector<Joint> MagnetJoint::design(const Contact& contact, const JointSettings& settings) const
    {
        const auto diameters = diametersFor(preferredJointSize(contact.area, settings));
        return arrangeRound(contact,
                            {.sizes    = diameters,
                             .coverage = kCoverage * settings.reinforcement,
                             .most     = mostWith(kMaxCount, settings),
                             .room     = [&](double diameter) { return Proportions::of(diameter, settings).room(settings); },
                             .make     = [&](const Vec2& at, double diameter, bool /*alone*/) { return makeMagnets(at, diameter, settings); }},
                            false);
    }
} // namespace geometry::section
