#pragma once

#include "geometry/section/math.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"
#include "geometry/section/placement.hpp"

#include <cstdint>
#include <optional>

/**
 * @file hand_joint.hpp
 * @brief One joint between two parts that touch, where the user wants it.
 */

namespace geometry::section
{
    enum class HandJointKind : std::uint8_t
    {
        Peg,       // round: lets the parts turn, if it is alone
        SquarePeg, // doesn't
        Dowel,     // a hole in each, and a peg of its own
        Magnet,    // a round pocket in each, for a magnet
    };

    struct HandJoint
    {
        HandJointKind kind      = HandJointKind::Peg;
        double        size      = 6.0; // mm across; of a square peg, from corner to corner
        double        length    = 8.0; // mm: how far it goes into the other part; of a dowel, into each; of a magnet, how thick it is
        double        clearance = 0.2; // mm between the two, on each side
        double        minWall   = 1.6; // mm of material left around it
    };

    /** @brief Two parts with a joint made in both. */
    struct HandJoined
    {
        Mesh                first;
        Mesh                second;
        std::optional<Mesh> dowel; // where it goes, if the joint has one
    };

    /**
     * @brief Makes a joint between two parts that touch: what sticks out of
     * the first at a point of its surface goes into a hole made in the second
     * around the same axis, so they match whatever the two look like.
     *
     * @param at A point of the first part's surface.
     * @param normal The way out of it there, a unit vector.
     * @return Nothing if either has too little material around that point for
     * it, or if the second does not touch the first there.
     * @throws SectionError if one is not closed.
     */
    [[nodiscard]] std::optional<HandJoined> joinByHand(const Mesh& first, const Mesh& second, const HandJoint& joint, const Vec3& at, const Vec3& normal,
                                                       const Monitor& monitor = {});

    /** @brief A cylinder around an axis through a point. */
    struct Reach
    {
        double radius = 0.0;
        double from   = 0.0; // along the axis, from the point
        double to     = 0.0;
    };

    /** @brief Whether a cylinder around a unit vector at a point is all inside a closed mesh. */
    [[nodiscard]] bool isSolidAround(const Mesh& mesh, const Vec3& at, const Vec3& way, const Reach& reach, const Monitor& monitor = {});
} // namespace geometry::section
