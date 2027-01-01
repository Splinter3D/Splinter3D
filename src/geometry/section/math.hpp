#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

/**
 * @file math.hpp
 * @brief The few vector types sectioning works with. Plain structs rather
 * than gp_* types: they are stored by the million and used in tight loops.
 */

namespace geometry::section
{
    struct Vec2
    {
        double x = 0.0;
        double y = 0.0;

        friend constexpr Vec2 operator+(const Vec2& a, const Vec2& b) noexcept
        {
            return {a.x + b.x, a.y + b.y};
        }

        friend constexpr Vec2 operator-(const Vec2& a, const Vec2& b) noexcept
        {
            return {a.x - b.x, a.y - b.y};
        }

        friend constexpr Vec2 operator*(const Vec2& a, double s) noexcept
        {
            return {a.x * s, a.y * s};
        }

        friend bool operator==(const Vec2&, const Vec2&) = default;
    };

    /** @brief z of the cross product: positive when b is counter-clockwise from a. */
    [[nodiscard]] constexpr double cross(const Vec2& a, const Vec2& b) noexcept
    {
        return a.x * b.y - a.y * b.x;
    }

    [[nodiscard]] constexpr double dot(const Vec2& a, const Vec2& b) noexcept
    {
        return a.x * b.x + a.y * b.y;
    }

    [[nodiscard]] inline double length(const Vec2& a) noexcept
    {
        return std::hypot(a.x, a.y);
    }

    struct Vec3
    {
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;

        [[nodiscard]] constexpr double operator[](std::size_t axis) const noexcept
        {
            if (axis == 0)
                return x;
            return axis == 1 ? y : z;
        }

        friend constexpr Vec3 operator+(const Vec3& a, const Vec3& b) noexcept
        {
            return {a.x + b.x, a.y + b.y, a.z + b.z};
        }

        friend constexpr Vec3 operator-(const Vec3& a, const Vec3& b) noexcept
        {
            return {a.x - b.x, a.y - b.y, a.z - b.z};
        }

        friend constexpr Vec3 operator-(const Vec3& a) noexcept
        {
            return {-a.x, -a.y, -a.z};
        }

        friend constexpr Vec3 operator*(const Vec3& a, double s) noexcept
        {
            return {a.x * s, a.y * s, a.z * s};
        }

        friend bool operator==(const Vec3&, const Vec3&) = default;
    };

    [[nodiscard]] constexpr double dot(const Vec3& a, const Vec3& b) noexcept
    {
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    [[nodiscard]] constexpr Vec3 cross(const Vec3& a, const Vec3& b) noexcept
    {
        return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    }

    [[nodiscard]] inline double length(const Vec3& a) noexcept
    {
        return std::sqrt(dot(a, a));
    }

    /** @brief a scaled to length 1; a null vector stays null. */
    [[nodiscard]] inline Vec3 normalized(const Vec3& a) noexcept
    {
        const double l = length(a);
        return l > 0.0 ? a * (1.0 / l) : a;
    }

    /** @brief The unit vector of an axis (0: X, 1: Y, 2: Z). */
    [[nodiscard]] constexpr Vec3 axisVector(std::size_t axis) noexcept
    {
        return {axis == 0 ? 1.0 : 0.0, axis == 1 ? 1.0 : 0.0, axis == 2 ? 1.0 : 0.0};
    }

    /** @brief Which of three is unlike the two others; they are not all the same. */
    [[nodiscard]] constexpr std::size_t oddOne(const std::array<bool, 3>& of) noexcept
    {
        if (of[1] == of[2])
            return 0;
        return of[0] == of[2] ? 1 : 2;
    }

    /** @brief An axis-aligned box; starts empty and grows with add(). */
    struct Box3
    {
        Vec3 min{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
                 std::numeric_limits<double>::infinity()};
        Vec3 max{-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
                 -std::numeric_limits<double>::infinity()};

        constexpr void add(const Vec3& p) noexcept
        {
            min = {std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z)};
            max = {std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z)};
        }

        constexpr void add(const Box3& other) noexcept
        {
            if (other.empty())
                return;
            add(other.min);
            add(other.max);
        }

        [[nodiscard]] constexpr bool empty() const noexcept
        {
            return min.x > max.x;
        }

        /** @brief Extents; null for an empty box. */
        [[nodiscard]] constexpr Vec3 size() const noexcept
        {
            return empty() ? Vec3{} : max - min;
        }

        [[nodiscard]] constexpr Vec3 center() const noexcept
        {
            return empty() ? Vec3{} : (min + max) * 0.5;
        }

        /** @brief Whether the two boxes share a volume, or come within margin of it. */
        [[nodiscard]] constexpr bool overlaps(const Box3& other, double margin = 0.0) const noexcept
        {
            return min.x <= other.max.x + margin && other.min.x <= max.x + margin && min.y <= other.max.y + margin &&
                   other.min.y <= max.y + margin && min.z <= other.max.z + margin && other.min.z <= max.z + margin;
        }

        [[nodiscard]] constexpr bool contains(const Box3& other) const noexcept
        {
            return min.x <= other.min.x && min.y <= other.min.y && min.z <= other.min.z && max.x >= other.max.x &&
                   max.y >= other.max.y && max.z >= other.max.z;
        }
    };

    /** @brief A rotation, as the images' coordinates along each output axis (rows). */
    struct Rotation
    {
        std::array<Vec3, 3> rows{Vec3{1.0, 0.0, 0.0}, Vec3{0.0, 1.0, 0.0}, Vec3{0.0, 0.0, 1.0}};

        friend constexpr Vec3 operator*(const Rotation& r, const Vec3& p) noexcept
        {
            return {dot(r.rows[0], p), dot(r.rows[1], p), dot(r.rows[2], p)};
        }

        /** @brief The rotation of angle (radians) around Z applied after this one. */
        [[nodiscard]] Rotation thenYaw(double angle) const noexcept
        {
            const double c = std::cos(angle);
            const double s = std::sin(angle);
            return {{rows[0] * c - rows[1] * s, rows[0] * s + rows[1] * c, rows[2]}};
        }
    };

    /** @brief The rotation that undoes another. */
    [[nodiscard]] constexpr Rotation inverse(const Rotation& r) noexcept
    {
        return {{Vec3{r.rows[0].x, r.rows[1].x, r.rows[2].x}, Vec3{r.rows[0].y, r.rows[1].y, r.rows[2].y}, Vec3{r.rows[0].z, r.rows[1].z, r.rows[2].z}}};
    }

    /** @brief Two unit vectors completing a unit vector n into a direct frame (u, v, n). */
    struct Basis
    {
        Vec3 u;
        Vec3 v;
        Vec3 n;

        [[nodiscard]] static Basis around(const Vec3& normal) noexcept
        {
            const Vec3 n = normalized(normal);
            // From the world axis furthest from n: never nearly parallel to it.
            const double ax   = std::abs(n.x);
            const double ay   = std::abs(n.y);
            const double az   = std::abs(n.z);
            Vec3         seed = {0.0, 0.0, 1.0};
            if (ax <= ay && ax <= az)
                seed = {1.0, 0.0, 0.0};
            else if (ay <= az)
                seed = {0.0, 1.0, 0.0};
            const Vec3 u = normalized(seed - n * dot(seed, n));
            return {u, cross(n, u), n};
        }
    };

    /** @brief The rotation that brings direction up onto +Z. */
    [[nodiscard]] inline Rotation rotationToZ(const Vec3& up) noexcept
    {
        const Basis basis = Basis::around(up);
        return {{basis.u, basis.v, basis.n}};
    }
} // namespace geometry::section
