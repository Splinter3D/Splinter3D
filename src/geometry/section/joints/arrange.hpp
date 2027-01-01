#pragma once

#include "geometry/section/joint.hpp"

#include <cstddef>
#include <functional>
#include <span>
#include <vector>

/**
 * @file arrange.hpp
 * @brief Where joints go on a contact: what the joint types share.
 */

namespace geometry::section
{
    /** @brief Sizes to try, each a fifth smaller than the one before, down to the smallest one. */
    [[nodiscard]] std::vector<double> sizesDown(double largest, double smallest);

    /**
     * @brief The outline of something round, or, if keyed, of a square with
     * rounded corners that fits in the same circle: what can't turn.
     *
     * @param grown How much larger all around, mm; negative for smaller.
     */
    [[nodiscard]] std::vector<Vec2> roundOrKeyed(const Vec2& at, double radius, double grown, bool keyed);

    /** @brief How good a set of joints is: how strong, two or more counting double since they also keep the parts from turning. */
    [[nodiscard]] double worth(std::span<const Joint> joints);

    /** @brief How many joints a contact may get, given how many it usually may. */
    [[nodiscard]] std::size_t mostWith(std::size_t usual, const JointSettings& settings);

    /** @brief What they bear together, each its share. */
    [[nodiscard]] double totalStrength(std::span<const Joint> joints);

    /** @brief How to put round joints on a contact. */
    struct RoundJoints
    {
        std::span<const double>                                       sizes;          // to try, the best first
        double                                                        coverage = 0.0; // share of the contact's area they should cover
        std::size_t                                                   most     = 2;   // on one contact
        std::function<JointRoom(double size)>                         room;
        std::function<Joint(const Vec2& at, double size, bool alone)> make; // alone: nothing else keeps the parts from turning
    };

    /**
     * @brief At least two joints, as far apart as the material allows, of the
     * first size of which two fit; one alone if two never do, or if it is worth more.
     */
    [[nodiscard]] std::vector<Joint> arrangeRound(const Contact& contact, const RoundJoints& how, bool pointsDown);

    /** @brief A place for a long joint. */
    struct Slot
    {
        Vec2   center;
        Vec2   along;           // unit vector: which way it is long
        double clearance = 0.0; // mm: the least there is along it
    };

    /**
     * @brief Up to `count` places where every point of a segment has at least
     * `radius` of material around it, as far apart as they can be and never
     * overlapping. If only one fits, it is the one with the most material.
     *
     * @param reach Half the segment's length.
     * @param directions Ways it may lie, unit vectors.
     */
    [[nodiscard]] std::vector<Slot> findSlots(const ClearanceMap& map, double reach, double radius, std::size_t count, std::span<const Vec2> directions);

    /** @brief The segment and radius that cover a rectangle and a wall around it: what findSlots() is to be asked. */
    struct SlotRoom
    {
        double reach  = 0.0;
        double radius = 0.0;

        [[nodiscard]] static SlotRoom around(double halfLength, double halfWidth, double wall);
    };
} // namespace geometry::section
