#include "geometry/section/joints/tenon_joint.hpp"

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
        // Every length of a tenon of a given width, mm.
        struct Proportions
        {
            double halfWidth;
            double halfLength; // along the cut
            double height;     // how far it sticks out
            double corner;     // radius
            double foot;       // height and width of the slope at its base
            double tip;        // height and width of the chamfer at its end
            double wall;       // solid material around the hole and beyond its end
            double bottomGap;  // between the end of the tenon and that of the hole: glue, dust

            static Proportions of(double width, const JointSettings& settings)
            {
                return {.halfWidth  = width / 2.0,
                        .halfLength = 1.25 * width,
                        .height     = std::max(1.25 * width, 4.0),
                        .corner     = 0.25 * width,
                        .foot       = std::min(0.12 * width, 1.0),
                        .tip        = std::min(0.15 * width, 1.5),
                        .wall       = std::max(0.3 * width, settings.minWall),
                        .bottomGap  = 0.5};
            }

            // The hole is widest at the cut.
            [[nodiscard]] SlotRoom across(const JointSettings& settings) const
            {
                const double more = foot + settings.clearance;
                return SlotRoom::around(halfLength + more, halfWidth + more, wall);
            }

            [[nodiscard]] double depthRoot() const
            {
                return std::max(wall, halfWidth);
            }

            [[nodiscard]] double depthOther() const
            {
                return height + bottomGap + wall;
            }
        };

        // Of the size joints should have on a contact: as strong as pegs that wide would be, being longer.
        double widthFor(double size, const JointSettings& settings)
        {
            return std::max(0.75 * size, settings.minSize);
        }

        Joint makeTenon(const Slot& slot, double width, bool pointsDown, const JointSettings& settings)
        {
            const auto   p       = Proportions::of(width, settings);
            const auto   room    = p.across(settings);
            const double gap     = settings.clearance;
            const double end     = p.height + p.bottomGap;
            const auto   outline = [&](double grown) {
                return roundedRectangle(slot.center, slot.along, p.halfLength + grown, p.halfWidth + grown, std::max(p.corner + grown, 0.1 * width));
            };

            Joint joint;
            joint.position   = slot.center;
            joint.size       = width;
            joint.length     = p.height;
            joint.strength   = 4.0 * p.halfLength * p.halfWidth;
            joint.room       = {.radius = room.reach + room.radius, .depthRoot = p.depthRoot(), .depthOther = p.depthOther()};
            joint.pointsDown = pointsDown;
            joint.plug       = {{outline(p.foot), 0.0}, {outline(0.0), p.foot}, {outline(0.0), p.height - p.tip}, {outline(-p.tip), p.height}};
            joint.socket     = {{outline(p.foot + gap), 0.0}, {outline(gap), p.foot}, {outline(gap), end - p.tip}, {outline(gap - p.tip), end}};
            return joint;
        }

        std::vector<Joint> tenonsOn(const Contact& contact, bool pointsDown, const JointSettings& settings)
        {
            // Every way they may lie: a joint half a turn away is the same.
            constexpr std::size_t   kWays = 12;
            std::array<Vec2, kWays> ways;
            for (std::size_t i = 0; i < kWays; ++i)
            {
                const double angle = std::numbers::pi * static_cast<double>(i) / static_cast<double>(kWays);
                ways[i]            = {std::cos(angle), std::sin(angle)};
            }

            std::vector<Joint> best;
            for (const double width : sizesDown(widthFor(preferredJointSize(contact.area, settings), settings), settings.minSize))
            {
                const auto p      = Proportions::of(width, settings);
                const auto room   = p.across(settings);
                const auto map    = pointsDown ? contact.clearance(p.depthOther(), p.depthRoot()) : contact.clearance(p.depthRoot(), p.depthOther());
                const auto wanted = std::clamp<std::size_t>(
                    static_cast<std::size_t>(std::ceil(TenonJoint::kCoverage * settings.reinforcement * contact.area / (4.0 * p.halfLength * p.halfWidth))), 1, mostWith(TenonJoint::kMaxCount, settings));
                std::vector<Joint> joints;
                std::ranges::transform(findSlots(map, room.reach, room.radius, wanted, ways), std::back_inserter(joints),
                                       [&](const Slot& slot) { return makeTenon(slot, width, pointsDown, settings); });
                const bool enough = joints.size() >= wanted;
                if (totalStrength(joints) > totalStrength(best))
                    best = std::move(joints);
                if (enough)
                    break;
            }
            return best;
        }
    } // namespace

    std::string_view TenonJoint::id() const noexcept
    {
        return "tenons";
    }

    double TenonJoint::reach(const JointSettings& settings) const
    {
        return Proportions::of(widthFor(settings.maxSize, settings), settings).height;
    }

    JointRoom TenonJoint::room(double size, const JointSettings& settings) const
    {
        // Across the narrow way: a cut that has no more than that can still be held.
        const auto p = Proportions::of(widthFor(size, settings), settings);
        return {.radius = p.across(settings).radius, .depthRoot = p.depthRoot(), .depthOther = p.depthOther()};
    }

    std::vector<Joint> TenonJoint::design(const Contact& contact, const JointSettings& settings) const
    {
        // On the part below, unless there is clearly more room for them on the other: as pegs.
        auto up = tenonsOn(contact, false, settings);
        if (!contact.mayPointDown || (!up.empty() && up.front().size >= widthFor(preferredJointSize(contact.area, settings), settings) * 0.999))
            return up;
        auto down = tenonsOn(contact, true, settings);
        return totalStrength(down) > 1.5 * totalStrength(up) ? down : up;
    }
} // namespace geometry::section
