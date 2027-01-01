#include "geometry/section/joints/dovetail_joint.hpp"

#include "geometry/section/joints/arrange.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <numeric>

namespace geometry::section
{
    namespace
    {
        // Every length of a dovetail whose foot has a given width, mm.
        struct Proportions
        {
            double halfWidth;  // of the tongue at its foot
            double halfLength; // of the tongue, along the slide
            double height;
            double flare;     // how much wider its end is, on each side
            double tip;       // height and width of the chamfer at its end
            double loose;     // gap on each side where the tongue enters the slot
            double tight;     // the same at the end of the slide
            double pocket;    // more room than that where the tongue goes in
            double wall;      // solid material around the slot and beyond its depth
            double bottomGap; // between the end of the tongue and the bottom of the slot

            static Proportions of(double width, const JointSettings& settings)
            {
                const double height = std::max(0.9 * width, 4.0);
                return {.halfWidth  = width / 2.0,
                        .halfLength = std::max(0.75 * width, 3.0),
                        .height     = height,
                        .flare      = 0.45 * height, // 24 degrees: enough to hold, and prints without support
                        .tip        = std::min(0.12 * width, 1.0),
                        .loose      = settings.clearance,
                        .tight      = 0.4 * settings.clearance,
                        .pocket     = 0.3,
                        .wall       = std::max(0.3 * width, settings.minWall),
                        .bottomGap  = 0.5};
            }

            // How far the tongue slides: all of it starts in the pocket.
            [[nodiscard]] double slide() const
            {
                return 2.0 * halfLength + loose + pocket;
            }

            // The slot goes from -back() to front() along the slide, from the middle of the tongue once in place.
            [[nodiscard]] double back() const
            {
                return halfLength + loose;
            }

            [[nodiscard]] double front() const
            {
                return slide() + halfLength + loose;
            }

            [[nodiscard]] double pocketHalfWidth() const
            {
                return halfWidth + flare + loose + pocket;
            }

            [[nodiscard]] SlotRoom across() const
            {
                return SlotRoom::around((back() + front()) / 2.0, pocketHalfWidth(), wall);
            }

            [[nodiscard]] double depthRoot() const
            {
                return std::max(wall, halfWidth);
            }

            [[nodiscard]] double depthOther() const
            {
                return height + bottomGap + wall;
            }

            [[nodiscard]] double strength() const
            {
                return 4.0 * halfWidth * halfLength;
            }
        };

        double widthFor(double size, const JointSettings& settings)
        {
            return std::max(0.75 * size, settings.minSize);
        }

        // slot.along: the way the part above slides.
        Joint makeDovetail(const Slot& slot, double width, bool pointsDown, const JointSettings& settings)
        {
            const auto p    = Proportions::of(width, settings);
            const auto room = p.across();
            // The pocket is where the tongue is before the slide, seen from the
            // part with the slot. If that is the part above, which moves
            // forward, the tongue moves backward: the pocket is in front.
            const Vec2 toPocket = slot.along * (pointsDown ? -1.0 : 1.0);
            const Vec2 across{-toPocket.y, toPocket.x};
            const Vec2 tongue = slot.center - toPocket * ((p.front() - p.back()) / 2.0);

            const auto slotAt = [&](double grown) { // the outline of the slot where the tongue is that much wider than at its foot
                const double      narrow = p.halfWidth + grown + p.tight;
                const double      wide   = p.halfWidth + grown + p.loose;
                const double      pocket = p.pocketHalfWidth();
                const std::array  corners{Vec2{-p.back(), -narrow}, Vec2{p.halfLength, -wide}, Vec2{p.halfLength, -pocket}, Vec2{p.front(), -pocket},
                                          Vec2{p.front(), pocket}, Vec2{p.halfLength, pocket}, Vec2{p.halfLength, wide}, Vec2{-p.back(), narrow}};
                std::vector<Vec2> outline;
                outline.reserve(corners.size());
                std::ranges::transform(corners, std::back_inserter(outline), [&](const Vec2& c) { return tongue + toPocket * c.x + across * c.y; });
                return outline;
            };
            const auto tongueAt = [&](double longer, double wider) {
                return roundedRectangle(tongue, toPocket, p.halfLength + longer, p.halfWidth + wider, 0.1 * width, 16);
            };

            const double shoulder = p.height - p.tip;
            Joint        joint;
            joint.position   = slot.center;
            joint.size       = width;
            joint.length     = p.height;
            joint.strength   = p.strength();
            joint.room       = {.radius = room.reach + room.radius, .depthRoot = p.depthRoot(), .depthOther = p.depthOther()};
            joint.pointsDown = pointsDown;
            joint.slide      = slot.along * p.slide();
            joint.plug       = {{tongueAt(0.0, 0.0), 0.0}, {tongueAt(0.0, p.flare), shoulder}, {tongueAt(-p.tip, p.flare - p.tip), p.height}};
            joint.socket     = {{slotAt(0.0), 0.0}, {slotAt(p.flare), shoulder}, {slotAt(p.flare), p.height + p.bottomGap}};
            return joint;
        }

        // One way of joining all the contacts of a cut.
        struct Choice
        {
            std::vector<std::vector<Joint>> joints;
            double                          held     = 0.0; // mm2 of contacts with a joint at least
            double                          strength = 0.0;

            void count(std::span<const Contact> contacts)
            {
                for (std::size_t i = 0; i < contacts.size(); ++i)
                {
                    held += joints[i].empty() ? 0.0 : contacts[i].area;
                    strength = std::accumulate(joints[i].begin(), joints[i].end(), strength, [](double sum, const Joint& joint) { return sum + joint.strength; });
                }
            }

            [[nodiscard]] bool isBetterThan(const Choice& other) const
            {
                constexpr double kSame = 1e-6;
                return held > other.held + kSame || (held > other.held - kSame && strength > other.strength + kSame);
            }

            [[nodiscard]] bool holdsAll() const
            {
                return std::ranges::none_of(joints, [](const auto& j) { return j.empty(); });
            }
        };

        // Along the cut's own axes: those the parts are cut along, so the material runs that way.
        constexpr std::array<Vec2, 2> kWays{Vec2{1.0, 0.0}, Vec2{0.0, 1.0}};

        // Joints of that width on every contact: a choice for each way to slide.
        std::array<Choice, kWays.size()> choicesOf(std::span<const Contact> contacts, double width, bool pointsDown, const JointSettings& settings, const Monitor& monitor)
        {
            const auto                       p    = Proportions::of(width, settings);
            const auto                       room = p.across();
            std::array<Choice, kWays.size()> choices;
            for (auto& choice : choices)
                choice.joints.resize(contacts.size());
            monitor.forEach(contacts.size(), [&](std::size_t i) {
                const auto map    = pointsDown ? contacts[i].clearance(p.depthOther(), p.depthRoot()) : contacts[i].clearance(p.depthRoot(), p.depthOther());
                const auto wanted = std::clamp<std::size_t>(static_cast<std::size_t>(std::ceil(DovetailJoint::kCoverage * settings.reinforcement * contacts[i].area / p.strength())), 1, mostWith(DovetailJoint::kMaxCount, settings));
                for (std::size_t way = 0; way < kWays.size(); ++way)
                    for (const auto& slot : findSlots(map, room.reach, room.radius, wanted, {&kWays[way], 1}))
                        choices[way].joints[i].push_back(makeDovetail(slot, width, pointsDown, settings));
            });
            for (auto& choice : choices)
                choice.count(contacts);
            return choices;
        }
    } // namespace

    std::string_view DovetailJoint::id() const noexcept
    {
        return "dovetails";
    }

    double DovetailJoint::reach(const JointSettings& settings) const
    {
        return Proportions::of(widthFor(settings.maxSize, settings), settings).height;
    }

    JointRoom DovetailJoint::room(double size, const JointSettings& settings) const
    {
        const auto p = Proportions::of(widthFor(size, settings), settings);
        return {.radius = p.across().radius, .depthRoot = p.depthRoot(), .depthOther = p.depthOther()};
    }

    std::vector<Joint> DovetailJoint::design(const Contact& contact, const JointSettings& settings) const
    {
        return designTogether({&contact, 1}, settings, {}).front();
    }

    std::vector<std::vector<Joint>> DovetailJoint::designTogether(std::span<const Contact> contacts, const JointSettings& settings,
                                                                  const Monitor& monitor) const
    {
        Choice best;
        best.joints.resize(contacts.size());
        if (contacts.empty())
            return best.joints;
        const double largest = std::ranges::max_element(contacts, {}, &Contact::area)->area;
        const bool   mayTurn = std::ranges::all_of(contacts, &Contact::mayPointDown);
        for (const double width : sizesDown(widthFor(preferredJointSize(largest, settings), settings), settings.minSize))
            for (const bool pointsDown : {false, true})
            {
                if (pointsDown && !mayTurn)
                    continue;
                for (auto& choice : choicesOf(contacts, width, pointsDown, settings, monitor))
                    if (choice.isBetterThan(best))
                        best = std::move(choice);
                if (best.holdsAll()) // turned over, or smaller, would not hold more
                    return best.joints;
            }
        return best.joints;
    }
} // namespace geometry::section
