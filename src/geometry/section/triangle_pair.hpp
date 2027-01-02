#pragma once

#include "geometry/section/math.hpp"
#include "geometry/section/mesh.hpp"

#include <array>
#include <cstddef>

/**
 * @file triangle_pair.hpp
 * @brief What unite() asks about a triangle of one solid, A, and one of
 * another, B.
 *
 * Seen from above: first which edges pass over or under a corner, then which
 * edges cross, then which triangles are over or under a corner, and last,
 * from these, which edges go through which triangles. Each answer is a sign,
 * 0 for no, worked out from the ones before, and always in the same way: the
 * two triangles on both sides of an edge get the same answer about it, to the
 * last bit. This is what keeps the surfaces closed, whatever rounding does.
 *
 * A is taken to be larger than it is by next to nothing: no two corners are
 * ever at the same height, or one right over the other.
 */

namespace geometry::section
{
    /** @brief A corner of A, and the way growing moves it (only the signs matter). */
    struct Corner
    {
        Vec3 at;
        Vec3 out;
    };

    /** @brief An edge of a triangle, between two of its corners, from the vertex with the lowest number: both triangles around it ask about it the same way. */
    struct Way
    {
        std::size_t from      = 0;
        std::size_t to        = 0;
        bool        isForward = true; // the triangle goes along it that way
    };

    /** @brief The edges of a triangle: edge i is between corners i and i + 1. */
    [[nodiscard]] std::array<Way, 3> waysOf(const Triangle& t) noexcept;

    /** @brief An edge that goes through a triangle of the other solid. */
    struct Piercing
    {
        int  sign = 0; // 1 if it comes out of the other solid there, -1 if it goes in, along its Way
        Vec3 at;
    };

    /** @brief Where the edges of each of two triangles go through the other. */
    struct TrianglePair
    {
        std::array<Piercing, 3> ofA; // by edge
        std::array<Piercing, 3> ofB;
        bool                    any = false;

        TrianglePair(const std::array<Corner, 3>& a, const std::array<Way, 3>& waysA, const std::array<Vec3, 3>& b, const std::array<Way, 3>& waysB) noexcept;
    };

    /**
     * @brief What a triangle of B says of a corner of A under it: 1 if the
     * triangle faces up, -1 if it faces down, 0 if the corner is not under
     * it. Added up over all of B, how many times over the corner is inside it.
     */
    [[nodiscard]] int insideUnder(const Corner& a, const std::array<Vec3, 3>& b, const std::array<Way, 3>& waysB) noexcept;

    /** @brief The same for a corner of B and a triangle of A under it: 1 if it faces down, -1 if it faces up. */
    [[nodiscard]] int insideOver(const Vec3& b, const std::array<Corner, 3>& a, const std::array<Way, 3>& waysA) noexcept;
} // namespace geometry::section
