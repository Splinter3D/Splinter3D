#pragma once

#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace geometry::section
{
    struct United
    {
        Mesh        mesh;       // closed
        std::size_t solids = 0; // how many it is made of: more than one if some touch no other
    };

    /**
     * @brief The boolean union of solids: one surface around all that is
     * inside any of them. What lies inside another is gone, and so are the
     * faces where two touch.
     *
     * Solids pushed into one another within one mesh are united as well.
     * Cavities stay, unless another solid fills them.
     *
     * The result is closed by construction, not by tolerance. Each question
     * about the two surfaces (is this corner over that edge, does this edge go
     * through that triangle) is answered once, from a few numbers and in one
     * place, and the answers about an edge or a triangle follow from those
     * about its corners and edges: rounding can move a point by next to
     * nothing, never leave a hole. Ties (faces that touch, corners on edges)
     * are settled as if the first solid were larger by next to nothing, so
     * what touches becomes one.
     *
     * This is the method of J. M. Smith and N. A. Dodgson, "A topologically
     * robust algorithm for Boolean operations on polyhedral shapes using
     * approximate arithmetic" (Computer-Aided Design, 2007), with that way of
     * settling ties from the Manifold library (Emmett Lalish).
     *
     * Before, coordinates closer than about a ten-millionth of the size of the
     * whole are made equal, so that parts of a cut model, which rounding moved
     * apart, touch again.
     *
     * @param meshes Closed surfaces facing outwards (see repair()).
     * @throws SectionError if one is not closed; Cancelled if the monitor says so.
     */
    [[nodiscard]] United unite(std::vector<Mesh> meshes, const Monitor& monitor = {});

    /** @brief What to keep of a solid and another. */
    enum class Combination : std::uint8_t
    {
        Without, // the first, less what is inside the second
        Common,  // what is inside both
    };

    /**
     * @brief The boolean difference, or intersection, of two solids, in the
     * same way as unite(). Ties are settled the other way round: a side they
     * share leaves nothing as thin as a sheet.
     *
     * @return Without any triangle if nothing is left.
     * @throws SectionError if one is not closed; Cancelled if the monitor says so.
     */
    [[nodiscard]] United combine(Mesh first, Mesh second, Combination how, const Monitor& monitor = {});
} // namespace geometry::section
