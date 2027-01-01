#include "application/service/shaping.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace application::service
{
    Measure measure(const SurfacePoint& from, const SurfacePoint& to)
    {
        const Vec3 way = to.at - from.at;
        return {length(way), {std::abs(way.x), std::abs(way.y), std::abs(way.z)}, std::acos(std::min(std::abs(dot(from.normal, to.normal)), 1.0)) * 180.0 / std::numbers::pi};
    }
} // namespace application::service
