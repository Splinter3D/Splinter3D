#include "scene_mesh.hpp"

#include "geometry/section/polygon.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <ranges>

namespace rendering::scene
{
    using geometry::section::normalized;

    namespace
    {
        constexpr Vec3 unit(std::size_t axis, double length = 1.0)
        {
            return {axis == 0 ? length : 0.0, axis == 1 ? length : 0.0, axis == 2 ? length : 0.0};
        }

        double radians(double degrees)
        {
            return degrees * std::numbers::pi / 180.0;
        }
    } // namespace

    std::uint8_t packLight(double light) noexcept
    {
        return static_cast<std::uint8_t>(std::lround(std::sqrt(std::clamp(light / kBrightest, 0.0, 1.0)) * 255.0));
    }

    Box3 Solid::box() const
    {
        Vec3 reach;
        for (std::size_t axis = 0; axis < 3; ++axis)
            reach = reach + Vec3{std::abs(axes.at(axis).x), std::abs(axes.at(axis).y), std::abs(axes.at(axis).z)} * half[axis];
        Box3 box;
        box.add(center - reach);
        box.add(center + reach);
        return box;
    }

    bool Solid::contains(const Vec3& point, double margin) const
    {
        const Vec3 offset = point - center;
        const Vec3 local{dot(offset, axes[0]), dot(offset, axes[1]), dot(offset, axes[2])};
        if (std::abs(local.z) > half.z - margin)
            return false;
        if (isRound)
            return std::hypot(local.x, local.y) < half.x - margin;
        return std::abs(local.x) < half.x - margin && std::abs(local.y) < half.y - margin;
    }

    bool Solid::isEntered(const Vec3& from, const Vec3& along, double& reach) const
    {
        const Vec3 offset = from - center;
        double     enter  = -std::numeric_limits<double>::infinity();
        double     leave  = std::numeric_limits<double>::infinity();
        // Between two planes across an axis.
        const auto cross = [&](std::size_t axis) {
            const double start = dot(offset, axes.at(axis));
            const double speed = dot(along, axes.at(axis));
            if (std::abs(speed) < 1e-12)
                return std::abs(start) <= half[axis];
            const double first  = (-half[axis] - start) / speed;
            const double second = (half[axis] - start) / speed;
            enter               = std::max(enter, std::min(first, second));
            leave               = std::min(leave, std::max(first, second));
            return true;
        };
        if (!cross(2))
            return false;
        if (isRound)
        {
            const double x = dot(offset, axes[0]);
            const double y = dot(offset, axes[1]);
            const double u = dot(along, axes[0]);
            const double v = dot(along, axes[1]);
            const double a = u * u + v * v;
            const double b = x * u + y * v;
            const double c = x * x + y * y - half.x * half.x;
            if (a < 1e-12)
            {
                if (c > 0.0)
                    return false;
            }
            else
            {
                const double inside = b * b - a * c;
                if (inside <= 0.0)
                    return false;
                const double root = std::sqrt(inside);
                enter             = std::max(enter, (-b - root) / a);
                leave             = std::min(leave, (-b + root) / a);
            }
        }
        else if (!cross(0) || !cross(1))
            return false;
        if (enter <= 0.0 || enter >= leave || enter >= reach)
            return false;
        reach = enter;
        return true;
    }

    Builder Builder::at(const Vec3& origin, double yaw, double tilt) const
    {
        Builder      moved = *this;
        const double c     = std::cos(radians(yaw));
        const double s     = std::sin(radians(yaw));
        const double ct    = std::cos(radians(tilt));
        const double st    = std::sin(radians(tilt));
        moved.origin_      = place(origin);
        moved.axes_[0]     = turn({c, s, 0.0});
        moved.axes_[1]     = turn({-s * ct, c * ct, st});
        moved.axes_[2]     = turn({s * st, -c * st, ct});
        return moved;
    }

    Vec3 Builder::turn(const Vec3& direction) const
    {
        return axes_[0] * direction.x + axes_[1] * direction.y + axes_[2] * direction.z;
    }

    Vec3 Builder::place(const Vec3& point) const
    {
        return origin_ + turn(point);
    }

    std::uint32_t Builder::vertex(const Vec3& position, const Vec3& normal, const Material& material, std::uint32_t solid) const
    {
        const Vec3 p      = place(position);
        const Vec3 n      = turn(normal);
        Vec3       colour = material.colour;
        Finish     finish = material.finish;
        if (finish == Finish::Ruler)
            colour = position; // the shader knows how steel looks, not where its marks are
        else if (finish == Finish::Strands && std::abs(axes_[2].x) > 0.5)
            finish = Finish::StrandsAroundX;
        piece_->box.add(p);
        piece_->vertices.push_back({{static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)},
                                    {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)},
                                    {static_cast<float>(colour.x), static_cast<float>(colour.y), static_cast<float>(colour.z), packFinish(finish, material.gloss)},
                                    {}});
        piece_->solids.push_back(solid);
        return static_cast<std::uint32_t>(piece_->vertices.size() - 1);
    }

    void Builder::triangle(std::uint32_t a, std::uint32_t b, std::uint32_t c) const
    {
        piece_->triangles.insert(piece_->triangles.end(), {a, b, c});
    }

    void Builder::quad(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) const
    {
        piece_->triangles.insert(piece_->triangles.end(), {a, b, c, a, c, d});
    }

    std::uint32_t Builder::addSolid(const Vec3& center, const Vec3& half, bool isRound, const Vec3& colour) const
    {
        solids_->push_back({place(center), axes_, half, isRound, colour});
        return static_cast<std::uint32_t>(solids_->size() - 1);
    }

    void Builder::grid(const Vec3& origin, const Vec3& u, const Vec3& v, std::array<std::size_t, 2> cells, const Skin& skin) const
    {
        const Vec3 normal = normalized(cross(u, v));
        const auto first  = static_cast<std::uint32_t>(piece_->vertices.size());
        const auto row    = static_cast<std::uint32_t>(cells[0] + 1);
        for (std::size_t j = 0; j <= cells[1]; ++j)
            for (std::size_t i = 0; i <= cells[0]; ++i)
                vertex(origin + u * (static_cast<double>(i) / static_cast<double>(cells[0])) + v * (static_cast<double>(j) / static_cast<double>(cells[1])), normal, *skin.material, skin.solid);
        for (std::uint32_t j = 0; j < cells[1]; ++j)
            for (std::uint32_t i = 0; i < cells[0]; ++i)
            {
                const std::uint32_t corner = first + j * row + i;
                quad(corner, corner + 1, corner + row + 1, corner + row);
            }
    }

    void Builder::box(const Vec3& base, const Vec3& size, const Material& material, double edge, double cell) const
    {
        RoundedBox shape;
        shape.half   = size * 0.5;
        shape.center = base + Vec3{0.0, 0.0, shape.half.z};
        shape.bevel  = std::min({edge, shape.half.x * 0.9, shape.half.y * 0.9, shape.half.z * 0.9});
        shape.inner  = shape.half - Vec3{shape.bevel, shape.bevel, shape.bevel};
        shape.skin   = {.material = &material, .solid = addSolid(shape.center, shape.half, false, material.colour)};
        if (cell > 0.0)
            for (std::size_t axis = 0; axis < 3; ++axis)
                shape.cells.at(axis) = std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(2.0 * shape.inner[axis] / cell)));

        addFaces(shape);
        for (std::size_t along = 0; along < 3; ++along)
            for (const bool isHighB : {false, true})
                for (const bool isHighA : {false, true})
                    addEdge(shape, along, isHighA, isHighB);
        addCorners(shape);
    }

    void Builder::addFaces(const RoundedBox& shape) const
    {
        for (std::size_t axis = 0; axis < 3; ++axis)
            for (const double side : {-1.0, 1.0})
            {
                // u turns left to v, as seen from outside.
                const std::size_t u = (axis + (side > 0.0 ? 1 : 2)) % 3;
                const std::size_t v = (axis + (side > 0.0 ? 2 : 1)) % 3;
                grid(shape.center + unit(axis, side * shape.half[axis]) - unit(u, shape.inner[u]) - unit(v, shape.inner[v]), unit(u, 2.0 * shape.inner[u]), unit(v, 2.0 * shape.inner[v]), {shape.cells.at(u), shape.cells.at(v)}, shape.skin);
            }
    }

    void Builder::addEdge(const RoundedBox& shape, std::size_t along, bool isHighA, bool isHighB) const
    {
        const std::size_t a        = (along + 1) % 3;
        const std::size_t b        = (along + 2) % 3;
        const Vec3        towardsA = unit(a, isHighA ? 1.0 : -1.0);
        const Vec3        towardsB = unit(b, isHighB ? 1.0 : -1.0);
        const Vec3        start    = shape.center + towardsA * shape.inner[a] + towardsB * shape.inner[b] - unit(along, shape.inner[along]);
        std::uint32_t     lastA    = 0;
        std::uint32_t     lastB    = 0;
        for (std::size_t k = 0; k <= shape.cells.at(along); ++k)
        {
            const Vec3 step  = unit(along, 2.0 * shape.inner[along] * static_cast<double>(k) / static_cast<double>(shape.cells.at(along)));
            const auto nextA = vertex(start + step + towardsA * shape.bevel, towardsA, *shape.skin.material, shape.skin.solid);
            const auto nextB = vertex(start + step + towardsB * shape.bevel, towardsB, *shape.skin.material, shape.skin.solid);
            if (k > 0 && isHighA == isHighB)
                quad(lastA, lastB, nextB, nextA);
            else if (k > 0)
                quad(lastB, lastA, nextA, nextB);
            lastA = nextA;
            lastB = nextB;
        }
    }

    void Builder::addCorners(const RoundedBox& shape) const
    {
        for (const double x : {-1.0, 1.0})
            for (const double y : {-1.0, 1.0})
                for (const double z : {-1.0, 1.0})
                {
                    const Vec3 middle = shape.center + Vec3{x * shape.inner.x, y * shape.inner.y, z * shape.inner.z};
                    const auto a      = vertex(middle + Vec3{x * shape.bevel, 0.0, 0.0}, {x, 0.0, 0.0}, *shape.skin.material, shape.skin.solid);
                    const auto b      = vertex(middle + Vec3{0.0, y * shape.bevel, 0.0}, {0.0, y, 0.0}, *shape.skin.material, shape.skin.solid);
                    const auto c      = vertex(middle + Vec3{0.0, 0.0, z * shape.bevel}, {0.0, 0.0, z}, *shape.skin.material, shape.skin.solid);
                    if (x * y * z > 0.0)
                        triangle(a, b, c);
                    else
                        triangle(a, c, b);
                }
    }

    void Builder::cylinder(const Vec3& base, double radius, double height, const Material& material, double edge, int sides) const
    {
        const double              bevel = std::min({edge, radius * 0.5, height * 0.4});
        const std::array<Vec2, 6> profile{{{0.0, 0.0}, {radius - bevel, 0.0}, {radius, bevel}, {radius, height - bevel}, {radius - bevel, height}, {0.0, height}}};
        lathe(base, profile, material, sides);
    }

    void Builder::lathe(const Vec3& base, std::span<const Vec2> profile, const Material& material, int sides) const
    {
        constexpr double kSharp = 0.766; // the cosine of 40 degrees
        double           radius = 0.0;
        double           top    = -std::numeric_limits<double>::infinity();
        double           foot   = std::numeric_limits<double>::infinity();
        for (const Vec2& point : profile)
        {
            radius = std::max(radius, point.x);
            top    = std::max(top, point.y);
            foot   = std::min(foot, point.y);
        }
        const auto id = addSolid(base + Vec3{0.0, 0.0, (top + foot) / 2.0}, {radius, radius, (top - foot) / 2.0}, true, material.colour);

        // Which way each stretch of the profile faces: to the right of its way up.
        std::vector<Vec2> facing;
        for (std::size_t i = 0; i + 1 < profile.size(); ++i)
        {
            const double x      = profile[i + 1].x - profile[i].x;
            const double y      = profile[i + 1].y - profile[i].y;
            const double length = std::max(std::hypot(x, y), 1e-9);
            facing.push_back({y / length, -x / length});
        }
        const auto ring = [&](const Vec2& point, const Vec2& normal) {
            const auto first = static_cast<std::uint32_t>(piece_->vertices.size());
            for (int side = 0; side <= sides; ++side)
            {
                const double angle = 2.0 * std::numbers::pi * side / sides;
                vertex(base + Vec3{point.x * std::cos(angle), point.x * std::sin(angle), point.y}, {normal.x * std::cos(angle), normal.x * std::sin(angle), normal.y}, material, id);
            }
            return first;
        };
        // The way it faces at a corner, as the stretch `i` has it: between both, unless it is sharp.
        const auto facingAt = [&](std::size_t i, std::size_t other) {
            if (other >= facing.size() || facing[i].x * facing[other].x + facing[i].y * facing[other].y < kSharp)
                return facing[i];
            const Vec2   sum{facing[i].x + facing[other].x, facing[i].y + facing[other].y};
            const double length = std::hypot(sum.x, sum.y);
            return Vec2{sum.x / length, sum.y / length};
        };
        for (std::size_t i = 0; i < facing.size(); ++i)
        {
            const auto low  = ring(profile[i], facingAt(i, i == 0 ? facing.size() : i - 1));
            const auto high = ring(profile[i + 1], facingAt(i, i + 1));
            for (std::uint32_t side = 0; side < static_cast<std::uint32_t>(sides); ++side)
            {
                if (profile[i].x > 0.0)
                    triangle(low + side, low + side + 1, high + side + 1);
                if (profile[i + 1].x > 0.0)
                    triangle(low + side, high + side + 1, high + side);
            }
        }
    }

    void Builder::plate(const Vec3& base, std::span<const Vec2> outline, double thickness, const Material& material) const
    {
        Box3 flat;
        for (const Vec2& point : outline)
            flat.add(Vec3{point.x, point.y, 0.0});
        const Vec3 middle = flat.center();
        const auto id     = addSolid(base + Vec3{middle.x, middle.y, thickness / 2.0}, {flat.size().x / 2.0, flat.size().y / 2.0, thickness / 2.0}, false, material.colour);

        geometry::section::Region region{.outer = geometry::section::Loop(outline.size()), .holes = {}};
        std::ranges::copy(std::views::iota(0U, static_cast<std::uint32_t>(outline.size())), region.outer.begin());
        const auto triangles = geometry::section::triangulate(outline, region);
        for (const bool isTop : {false, true})
        {
            const auto first = static_cast<std::uint32_t>(piece_->vertices.size());
            for (const Vec2& point : outline)
                vertex(base + Vec3{point.x, point.y, isTop ? thickness : 0.0}, {0.0, 0.0, isTop ? 1.0 : -1.0}, material, id);
            for (const auto& [a, b, c] : triangles)
                triangle(first + a, first + (isTop ? b : c), first + (isTop ? c : b));
        }
        for (std::size_t i = 0; i < outline.size(); ++i)
        {
            const Vec2& from   = outline[i];
            const Vec2& to     = outline[(i + 1) % outline.size()];
            const Vec3  normal = normalized({to.y - from.y, from.x - to.x, 0.0});
            const Vec3  up{0.0, 0.0, thickness};
            const Vec3  a = base + Vec3{from.x, from.y, 0.0};
            const Vec3  b = base + Vec3{to.x, to.y, 0.0};
            const auto  p = vertex(a, normal, material, id);
            const auto  q = vertex(b, normal, material, id);
            const auto  r = vertex(b + up, normal, material, id);
            const auto  s = vertex(a + up, normal, material, id);
            quad(p, q, r, s);
        }
    }

    void Builder::bar(std::span<const Vec3> path, double radius, const Material& material, int sides) const
    {
        std::uint32_t before = 0;
        Vec3          side;
        for (std::size_t i = 0; i < path.size(); ++i)
        {
            const Vec3 along = normalized(path[std::min(i + 1, path.size() - 1)] - path[i == 0 ? 0 : i - 1]);
            // Carried along, so that the bar does not twist.
            if (i == 0)
                side = std::abs(along.z) < 0.9 ? cross(along, {0.0, 0.0, 1.0}) : cross(along, {1.0, 0.0, 0.0});
            side             = normalized(side - along * dot(side, along));
            const Vec3 other = cross(along, side);
            const auto first = static_cast<std::uint32_t>(piece_->vertices.size());
            for (int k = 0; k <= sides; ++k)
            {
                const double angle  = 2.0 * std::numbers::pi * k / sides;
                const Vec3   normal = side * std::cos(angle) + other * std::sin(angle);
                vertex(path[i] + normal * radius, normal, material, kNoSolid);
            }
            if (i > 0)
                for (std::uint32_t k = 0; k < static_cast<std::uint32_t>(sides); ++k)
                    quad(before + k, before + k + 1, first + k + 1, first + k);
            before = first;
        }
    }

    void Builder::sheet(const Vec3& corner, const Vec3& u, const Vec3& v, const Material& material, double cell) const
    {
        const auto count = [cell](const Vec3& side) { return std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(std::sqrt(dot(side, side)) / cell))); };
        grid(corner, u, v, {count(u), count(v)}, {.material = &material, .solid = kNoSolid});
    }

    std::vector<Vec3> rounded(std::span<const Vec3> path)
    {
        constexpr int     kSteps = 5;
        std::vector<Vec3> bent;
        for (std::size_t i = 0; i + 1 < path.size(); ++i)
        {
            // Catmull and Rom's curve: on both sides of a point, it goes the way its neighbours are from each other.
            const Vec3& a = path[i == 0 ? 0 : i - 1];
            const Vec3& b = path[i];
            const Vec3& c = path[i + 1];
            const Vec3& d = path[std::min(i + 2, path.size() - 1)];
            for (int step = 0; step < kSteps; ++step)
            {
                const double s = static_cast<double>(step) / kSteps;
                bent.push_back(b + ((c - a) * s + (a * 2.0 - b * 5.0 + c * 4.0 - d) * (s * s) + (b * 3.0 - a - c * 3.0 + d) * (s * s * s)) * 0.5);
            }
        }
        if (!path.empty())
            bent.push_back(path.back());
        return bent;
    }
} // namespace rendering::scene
