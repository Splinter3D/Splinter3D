#include "geometry/section/joints/arrange.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <numbers>
#include <numeric>

namespace geometry::section
{
    namespace
    {
        constexpr double      kKeyCorner = 0.3;  // of a keyed outline: radius of its corners over half its side
        constexpr std::size_t kMostTried = 3000; // centres of long joints: more would only be closer to each other

        double squaredDistance(const Vec2& a, const Vec2& b)
        {
            return dot(a - b, a - b);
        }

        // Every place for a slot, each along the direction with the most material around.
        std::vector<Slot> placesFor(const ClearanceMap& map, double reach, double radius, std::span<const Vec2> directions)
        {
            // Looked at a cell apart, in the cell each point falls in: what that may miss is added.
            const Grid&  grid    = map.grid;
            const double needed  = radius + (std::numbers::sqrt2 / 2.0 + 0.5) * grid.cell;
            const auto   around  = [&](const Vec2& p) { return static_cast<double>(map.distance[grid.index(grid.column(p.x), grid.row(p.y))]); };
            const int    samples = std::max(static_cast<int>(std::ceil(reach / grid.cell)), 1); // on each side of the centre

            std::vector<std::size_t> open;
            for (std::size_t i = 0; i < map.distance.size(); ++i)
                if (static_cast<double>(map.distance[i]) >= needed)
                    open.push_back(i);
            const std::size_t step = open.size() / kMostTried + 1;

            std::vector<Slot> slots;
            for (std::size_t i = 0; i < open.size(); i += step)
            {
                Slot best{.center = grid.center(open[i]), .along = {}, .clearance = 0.0};
                for (const Vec2& along : directions)
                {
                    double least = std::numeric_limits<double>::infinity();
                    for (int s = -samples; s <= samples && least >= needed; ++s)
                        least = std::min(least, around(best.center + along * (reach * static_cast<double>(s) / static_cast<double>(samples))));
                    if (least >= needed && least > best.clearance)
                    {
                        best.along     = along;
                        best.clearance = least;
                    }
                }
                if (best.clearance > 0.0)
                    slots.push_back(best);
            }
            return slots;
        }

        // At most `count` of them, that far apart. As ClearanceMap::spread(): the
        // ends first, then always the one furthest from those chosen.
        std::vector<Slot> spreadOut(const std::vector<Slot>& slots, std::size_t count, double spacing)
        {
            const auto furthestFrom = [&](const Vec2& p) {
                return *std::ranges::max_element(slots, {}, [&](const Slot& s) { return squaredDistance(p, s.center); });
            };
            std::vector<Slot>   chosen{furthestFrom(slots.front().center)};
            std::vector<double> nearest(slots.size(), std::numeric_limits<double>::infinity());
            while (chosen.size() < count)
            {
                for (std::size_t i = 0; i < slots.size(); ++i)
                    nearest[i] = std::min(nearest[i], squaredDistance(slots[i].center, chosen.back().center));
                const auto next = std::ranges::max_element(nearest);
                if (*next < spacing * spacing)
                    break;
                chosen.push_back(slots[static_cast<std::size_t>(next - nearest.begin())]);
            }
            return chosen;
        }

        // The one where there is the most material; in a long strip, its middle.
        Slot middleOf(const std::vector<Slot>& slots)
        {
            const double most = std::ranges::max_element(slots, {}, &Slot::clearance)->clearance * 0.98;
            Vec2         sum;
            double       good = 0.0;
            for (const auto& slot : slots)
                if (slot.clearance >= most)
                {
                    sum = sum + slot.center;
                    good += 1.0;
                }
            const Vec2 middle = sum * (1.0 / good);
            return *std::ranges::min_element(slots, {}, [&](const Slot& s) {
                return s.clearance >= most ? squaredDistance(s.center, middle) : std::numeric_limits<double>::infinity();
            });
        }
    } // namespace

    std::vector<double> sizesDown(double largest, double smallest)
    {
        std::vector<double> sizes;
        for (double size = largest; size > smallest; size *= 0.8)
            sizes.push_back(size);
        sizes.push_back(smallest);
        return sizes;
    }

    std::vector<Vec2> roundOrKeyed(const Vec2& at, double radius, double grown, bool keyed)
    {
        if (!keyed)
            return roundedSquare(at, radius + grown, radius + grown);
        const double half = radius / ((1.0 - kKeyCorner) * std::numbers::sqrt2 + kKeyCorner);
        return roundedSquare(at, half + grown, std::max(half * kKeyCorner + grown, 0.1 * (half + grown)));
    }

    double totalStrength(std::span<const Joint> joints)
    {
        return std::accumulate(joints.begin(), joints.end(), 0.0, [](double sum, const Joint& joint) { return sum + joint.strength; });
    }

    double worth(std::span<const Joint> joints)
    {
        const double sum = totalStrength(joints);
        return joints.size() >= 2 ? 2.0 * sum : sum;
    }

    std::size_t mostWith(std::size_t usual, const JointSettings& settings)
    {
        return static_cast<std::size_t>(std::ceil(static_cast<double>(usual) * settings.reinforcement));
    }

    std::vector<Joint> arrangeRound(const Contact& contact, const RoundJoints& how, bool pointsDown)
    {
        std::vector<Joint> alone;
        for (const double size : how.sizes)
        {
            const JointRoom room = how.room(size);
            const auto      map  = pointsDown ? contact.clearance(room.depthOther, room.depthRoot) : contact.clearance(room.depthRoot, room.depthOther);

            const double section = std::numbers::pi * size * size / 4.0;
            const auto   wanted  = static_cast<std::size_t>(std::ceil(how.coverage * contact.area / section));
            const auto   spots   = map.spread(room.radius, std::max(2.0 * room.radius, 2.5 * size), std::clamp<std::size_t>(wanted, 2, how.most));
            if (spots.size() >= 2)
            {
                std::vector<Joint> joints;
                joints.reserve(spots.size());
                std::ranges::transform(spots, std::back_inserter(joints), [&](const Vec2& spot) { return how.make(spot, size, false); });
                return worth(joints) >= worth(alone) ? joints : alone; // thin ones may be worth less than a single wide one
            }
            if (alone.empty() && !spots.empty())
                alone.push_back(how.make(map.best().position, size, true));
        }
        return alone;
    }

    std::vector<Slot> findSlots(const ClearanceMap& map, double reach, double radius, std::size_t count, std::span<const Vec2> directions)
    {
        if (map.distance.empty() || count == 0)
            return {};
        const auto slots = placesFor(map, reach, radius, directions);
        if (slots.empty())
            return {};

        auto chosen = spreadOut(slots, count, 2.0 * (reach + radius));
        if (chosen.size() >= 2)
            return chosen;
        return {middleOf(slots)};
    }

    SlotRoom SlotRoom::around(double halfLength, double halfWidth, double wall)
    {
        const double reach = std::max(halfLength - 0.5 * halfWidth, 0.0);
        return {.reach = reach, .radius = std::hypot(halfLength - reach, halfWidth) + wall};
    }
} // namespace geometry::section
