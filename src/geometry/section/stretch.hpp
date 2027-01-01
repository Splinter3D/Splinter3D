#pragma once

#include "geometry/occt/parallel_for.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/section/math.hpp"
#include "geometry/section/placement.hpp"

#include <array>

namespace geometry::section
{
    /** @brief What takes a shape to one of another size: a linear map, by the images' coordinates along each axis (rows). */
    struct Linear
    {
        std::array<Vec3, 3> rows{Vec3{1.0, 0.0, 0.0}, Vec3{0.0, 1.0, 0.0}, Vec3{0.0, 0.0, 1.0}};

        friend constexpr Vec3 operator*(const Linear& m, const Vec3& p) noexcept
        {
            return {dot(m.rows[0], p), dot(m.rows[1], p), dot(m.rows[2], p)};
        }

        /** @brief first, then this one. */
        [[nodiscard]] Linear after(const Linear& first) const noexcept;

        /** @brief What undoes it. It must not flatten anything. */
        [[nodiscard]] Linear inverse() const noexcept;

        /** @brief How many times as much volume there is after as before. */
        [[nodiscard]] double volume() const noexcept;

        friend bool operator==(const Linear&, const Linear&) = default;
    };

    /**
     * @brief What makes a shape `factors` times as large along the axes of the
     * scene, once it is turned by `rotation` there.
     */
    [[nodiscard]] Linear scaling(const Vec3& factors, const Rotation& rotation = {});

    /**
     * @brief A shape with each of its points moved there. A mesh stays the
     * same triangles, in the same order; anything else is rebuilt.
     *
     * @throws std::runtime_error if a shape that is no mesh can't be.
     */
    [[nodiscard]] occt::Shape stretched(const occt::Shape& shape, const Linear& how, const occt::ParallelFor& parallelFor = {});

    /**
     * @brief The box around a shape once placed, touching it: not the box
     * around its box, larger once it is turned. Reads every point of a mesh.
     */
    [[nodiscard]] Box3 boxAround(const occt::Shape& shape, const Placement& placement, const occt::ParallelFor& parallelFor = {});
} // namespace geometry::section
