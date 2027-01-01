#include "cut_placement.hpp"

#include "geometry/section/placement.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace application::service
{
    namespace
    {
        namespace section = geometry::section;

        std::array<Vec3, 8> cornersOf(const Box3& box)
        {
            std::array<Vec3, 8> corners;
            for (std::size_t i = 0; i < corners.size(); ++i)
                corners[i] = {(i & 1U) != 0 ? box.max.x : box.min.x, (i & 2U) != 0 ? box.max.y : box.min.y, (i & 4U) != 0 ? box.max.z : box.min.z};
            return corners;
        }
    } // namespace

    CutPlacement CutPlacement::across(const Box3& box)
    {
        const Vec3  size = box.size();
        std::size_t axis = 2;
        for (const std::size_t other : {std::size_t{0}, std::size_t{1}})
            if (size[other] > size[axis])
                axis = other;
        return across(box, axis);
    }

    CutPlacement CutPlacement::across(const Box3& box, std::size_t axis)
    {
        return {axis, box.center()[axis], {}};
    }

    Vec3 CutPlacement::normal() const
    {
        constexpr double kRadians = std::numbers::pi / 180.0;
        const double     first    = tilts[0] * kRadians;
        const double     second   = tilts[1] * kRadians;
        // Straight, it must be so exactly: the cut is then across the axis.
        return section::axisVector(axis) * (std::cos(first) * std::cos(second)) + section::axisVector((axis + 1) % 3) * (std::cos(first) * std::sin(second)) -
               section::axisVector((axis + 2) % 3) * std::sin(first);
    }

    Vec3 CutPlacement::center(const Box3& box) const
    {
        const Vec3 middle = box.center();
        return middle + section::axisVector(axis) * (position - middle[axis]);
    }

    Plane CutPlacement::plane(const Box3& box) const
    {
        const Vec3 up = normal();
        return {up, dot(up, center(box))};
    }

    std::pair<double, double> CutPlacement::range(const Box3& box) const
    {
        const Vec3   up   = normal();
        const Vec3   half = box.size() * 0.5;
        const double more = half[axis] + (std::abs(up[(axis + 1) % 3]) * half[(axis + 1) % 3] + std::abs(up[(axis + 2) % 3]) * half[(axis + 2) % 3]) / up[axis];
        const double at   = box.center()[axis];
        return {at - more, at + more};
    }

    void CutPlacement::moveTo(const Vec3& point, const Box3& box)
    {
        const Vec3 up         = normal();
        const auto [from, to] = range(box);
        position              = std::clamp(position + dot(up, point - center(box)) / up[axis], from, to);
    }

    std::array<Vec3, 4> CutPlacement::outline(const Box3& box) const
    {
        constexpr double kMargin = 0.06; // of the box
        const Vec3       up      = normal();
        const Vec3       along   = section::axisVector((axis + 1) % 3);
        const Vec3       u       = section::normalized(along - up * dot(along, up));
        const Vec3       v       = cross(up, u);
        const Vec3       middle  = center(box);

        std::array<double, 2> low{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
        std::array<double, 2> high{-low[0], -low[1]};
        for (const Vec3& corner : cornersOf(box))
            for (std::size_t i = 0; i < 2; ++i)
            {
                const double at = dot(i == 0 ? u : v, corner - middle);
                low[i]          = std::min(low[i], at);
                high[i]         = std::max(high[i], at);
            }
        const double margin = kMargin * length(box.size());
        for (std::size_t i = 0; i < 2; ++i)
        {
            low[i] -= margin;
            high[i] += margin;
        }
        return {middle + u * low[0] + v * low[1], middle + u * high[0] + v * low[1], middle + u * high[0] + v * high[1], middle + u * low[0] + v * high[1]};
    }

    bool crosses(const Plane& plane, const Box3& box, const Transform& placement)
    {
        const auto place = section::fromTransform(placement);
        bool       above = false;
        bool       below = false;
        for (const Vec3& corner : cornersOf(box))
            (plane.distance(place(corner)) > 0.0 ? above : below) = true;
        return above && below;
    }
} // namespace application::service
