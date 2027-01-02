#pragma once

#include "geometry/section/math.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/polygon.hpp"

#include <cstdint>
#include <map>
#include <span>
#include <vector>

namespace geometry::section
{
    /** @brief The points p with dot(normal, p) == offset. Its normal points "above". */
    struct Plane
    {
        Vec3   normal{0.0, 0.0, 1.0}; // of length 1
        double offset = 0.0;

        /** @brief Signed distance: positive above. */
        [[nodiscard]] constexpr double distance(const Vec3& p) const noexcept
        {
            return dot(normal, p) - offset;
        }

        /** @brief The frame positions on the plane are given in: see to2d() and to3d(). */
        [[nodiscard]] Basis basis() const noexcept
        {
            return Basis::around(normal);
        }
    };

    /** @brief Coordinates of p along the plane; its distance to it is dropped. */
    [[nodiscard]] constexpr Vec2 to2d(const Basis& basis, const Vec3& p) noexcept
    {
        return {dot(basis.u, p), dot(basis.v, p)};
    }

    /** @brief The point at p on a plane of that offset, then height along its normal. */
    [[nodiscard]] constexpr Vec3 to3d(const Basis& basis, double offset, const Vec2& p, double height = 0.0) noexcept
    {
        return basis.u * p.x + basis.v * p.y + basis.n * (offset + height);
    }

    /** @brief Which side of a cut a part is on. */
    enum class Side : std::uint8_t
    {
        Below,
        Above,
    };

    struct Halves
    {
        Mesh below; // empty if the mesh is entirely above
        Mesh above;
        bool closed = true; // false if the outline of the cut had gaps: the mesh was not a closed surface there
    };

    /**
     * @brief Cuts a mesh in two and closes both halves with flat faces, whose
     * triangles get Triangle::cut = cut.
     *
     * If the mesh is a closed surface, so are the halves, wherever the plane
     * goes: through vertices, along edges or in a face. This holds by
     * construction, not by tolerance: a vertex is either above or below (on the
     * plane counts as above), each edge between the two gets one point that all
     * the triangles around it use, and the face closing a half uses every
     * edge of its outline once. A plane through vertices only makes some
     * triangles flat. Gaps in the outline of an open mesh are closed with
     * straight lines.
     *
     * Every vertex of the mesh is expected to be used (see compact()).
     */
    [[nodiscard]] Halves split(const Mesh& mesh, const Plane& plane, std::int32_t cut, const Monitor& monitor = {});

    /**
     * @brief Which triangles of a part lie on each of its cuts: looked up
     * once rather than each time one of its faces is needed. Holds as long as
     * the part does not change.
     */
    class CutFaces
    {
      public:
        CutFaces() = default;
        explicit CutFaces(const Mesh& part, const Monitor& monitor = {});

        /** @brief Indices of the triangles on that cut, in order; none if the part does not touch it. */
        [[nodiscard]] std::span<const std::uint32_t> on(std::int32_t cut) const;

        /** @brief The cuts the part touches, by number. */
        [[nodiscard]] std::vector<std::int32_t> cuts() const;

      private:
        std::map<std::int32_t, std::vector<std::uint32_t>> byCut_;
    };

    /**
     * @brief One flat step of a solid built around an axis: its outline there,
     * counter-clockwise around the plane's normal, and how far along that normal.
     */
    struct Ring
    {
        std::vector<Vec2> outline;
        double            height = 0.0;
    };

    /**
     * @brief A solid standing on a cut: rings with the same number of points,
     * the first at height 0, joined point to point and closed by a flat end.
     */
    using Loft = std::vector<Ring>;

    /**
     * @brief Adds to a part the solids standing on one of its cut faces, or
     * takes them out of it: those going away from the part stick out of it
     * (pegs), those going into it are carved (sockets).
     *
     * No boolean operation is involved. The face is triangulated again around
     * the solids' outlines and their walls are sewn to it, so a closed part
     * stays closed. In return, each solid must stand strictly within the
     * face, clear of the others, and a carved one must stay inside the part:
     * see ClearanceMap for how to find such places.
     *
     * Where a part is made of solids pushed into one another, a carved solid
     * is taken out of each of those it stands in: they are printed as one, and
     * what one of them left would fill the hole.
     *
     * @param side Which side of the cut the part is on.
     * @throws std::invalid_argument if the part has no face on that cut, or a
     * solid does not stand within it.
     */
    void addLofts(Mesh& part, const Plane& plane, std::int32_t cut, Side side, std::span<const Loft> lofts);

    /**
     * @brief For each solid, whether it stands within the part's face, so that
     * addLofts() takes it. A closed part's face is what a ClearanceMap says;
     * where gaps were closed with straight lines, it can be tangled.
     *
     * @param triangles The part's, on the cut: see CutFaces.
     */
    [[nodiscard]] std::vector<bool> standWithinFace(const Mesh& part, std::span<const std::uint32_t> triangles, const Plane& plane, Side side,
                                                    std::span<const Loft> lofts);
} // namespace geometry::section
