#pragma once

#include "geometry/section/math.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"
#include "geometry/section/placement.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

/**
 * @file face_fit.hpp
 * @brief Bringing models together by hand: a flat side of one against one of another.
 */

namespace geometry::section
{
    /** @brief A flat side of a model. */
    struct FlatFace
    {
        Vec3                             center;     // of its area
        Vec3                             normal;     // unit vector, outwards
        double                           area = 0.0; // mm2; 0 if there is only a point
        std::vector<std::array<Vec3, 2>> rim;        // the edges around it and around its holes
    };

    enum class Extent : std::uint8_t
    {
        Connected, // as far as it goes
        Plane,     // all that is flat in that plane: a cut often leaves several sides
    };

    /** @brief The flat side around a point of a mesh's surface; where the surface is curved, what is flat of it there, however small. */
    [[nodiscard]] FlatFace flatFaceAt(const Mesh& mesh, const Vec3& at, const Vec3& normal, Extent extent = Extent::Connected, const Monitor& monitor = {});

    /** @brief A side once its model is moved. */
    [[nodiscard]] FlatFace moved(FlatFace face, const Placement& how);

    /** @brief The smallest rotation that turns a unit vector onto another. */
    [[nodiscard]] Rotation turnOnto(const Vec3& from, const Vec3& to);

    /** @brief A turn around an axis through a point, radians. */
    [[nodiscard]] Placement turnAround(const Vec3& at, const Vec3& axis, double angle);

    /** @brief How a model moves for a side of it to go exactly over another's; nothing unless the two have the same outline, as both sides of a cut do. */
    [[nodiscard]] std::optional<Placement> faceOver(const FlatFace& moving, const FlatFace& still);

    /** @brief How a model moves for a side of it to lie against another's, its middle at a point: turned as little as it takes. */
    [[nodiscard]] Placement faceAgainst(const FlatFace& moving, const FlatFace& still, const Vec3& at);
} // namespace geometry::section
