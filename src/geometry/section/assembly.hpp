#pragma once

#include "geometry/section/math.hpp"
#include "geometry/section/sectioning.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace geometry::section
{
    /**
     * @brief One step of putting a split model back together: pieces that one
     * cut separated become one again.
     */
    struct AssemblyStep
    {
        /** @brief A part as printed, or several that earlier steps put together. */
        struct Piece
        {
            std::vector<std::size_t>   parts;         // in order
            std::optional<std::size_t> step;          // the one that made it; none for a part as printed
            bool                       above = false; // on that side of the cut: it goes down on the others
        };

        std::size_t              cut = 0;
        std::vector<Piece>       pieces;      // those below first
        std::vector<std::size_t> connections; // between them, as indices
        Vec3                     apart;       // see Connection
        Vec3                     slide;
        bool                     glue = false; // no joint holds some of the pieces

        /** @brief Every part of every piece. */
        [[nodiscard]] std::vector<std::size_t> parts() const;
    };

    /**
     * @brief How to put the parts back together, in an order that always works:
     * the cuts, undone from the last to the first.
     *
     * A cut goes all the way through what it cuts. Once the cuts made after it
     * are undone, each side of it is in one piece, or a few, and nothing is in
     * the way of moving them straight towards each other: no part ever has to
     * be slipped in between two others.
     *
     * Parts that touch no other are in no step.
     */
    [[nodiscard]] std::vector<AssemblyStep> assemblySteps(std::size_t parts, std::span<const Connection> connections);
} // namespace geometry::section
