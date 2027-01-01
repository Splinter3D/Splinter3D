#include "geometry/section/build_volume.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <numeric>
#include <tuple>

namespace geometry::section
{
    namespace
    {
        // A shape as large as the bed fits: rounding must not decide otherwise.
        constexpr double kTolerance = 1e-6;

        constexpr double radians(int degrees)
        {
            return static_cast<double>(degrees) * std::numbers::pi / 180.0;
        }

        // Pieces of a length, each at most `room` long, all but the last with joints `reach` long.
        int piecesAlong(double extent, double room, double reach)
        {
            if (extent <= room + kTolerance)
                return 1;
            const double usable = std::max(room - reach, 0.25 * room);
            return static_cast<int>(std::ceil(extent / usable - kTolerance));
        }
    } // namespace

    BuildVolume BuildVolume::shrunk(double margin) const
    {
        BuildVolume result = *this;
        result.width       = std::max(width - 2.0 * margin, 0.0);
        result.depth       = std::max(depth - 2.0 * margin, 0.0);
        result.height      = std::max(height - margin, 0.0);
        return result;
    }

    std::optional<double> yawToFit(const BuildVolume& volume, std::span<const Vec2> outline)
    {
        std::optional<double> best;
        double                bestArea = std::numeric_limits<double>::infinity();
        for (int degrees = 0; degrees < 180; ++degrees)
        {
            const double angle = radians(degrees);
            const double c     = std::cos(angle);
            const double s     = std::sin(angle);
            const auto   turn  = [&](const Vec2& p) {
                return Vec2{p.x * c - p.y * s, p.x * s + p.y * c};
            };
            Vec2 min{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
            Vec2 max = min * -1.0;
            for (const auto& point : outline)
            {
                const Vec2 p = turn(point);
                min          = {std::min(min.x, p.x), std::min(min.y, p.y)};
                max          = {std::max(max.x, p.x), std::max(max.y, p.y)};
            }
            const Vec2 size = max - min;
            if (volume.shape == BedShape::Round)
            {
                const Vec2   middle   = (min + max) * 0.5;
                const double furthest = std::accumulate(outline.begin(), outline.end(), 0.0, [&](double most, const Vec2& point) { return std::max(most, length(turn(point) - middle)); });
                if (2.0 * furthest > volume.width + kTolerance)
                    continue;
            }
            else if (size.x > volume.width + kTolerance || size.y > volume.depth + kTolerance)
                continue;
            if (size.x * size.y < bestArea * (1.0 - 1e-9))
            {
                bestArea = size.x * size.y;
                best     = angle;
            }
        }
        return best;
    }

    namespace
    {
        bool fitsWithUp(const BuildVolume& volume, const Vec3& size, std::size_t up)
        {
            if (size[up] > volume.height + kTolerance)
                return false;
            const Vec2 half{size[(up + 1) % 3] / 2.0, size[(up + 2) % 3] / 2.0};
            const auto corners = std::array{Vec2{-half.x, -half.y}, Vec2{half.x, -half.y}, half, Vec2{-half.x, half.y}};
            return yawToFit(volume, corners).has_value();
        }

        std::size_t thinnestSide(const Vec3& size)
        {
            if (size.x <= size.y)
                return size.x <= size.z ? 0U : 2U;
            return size.y <= size.z ? 1U : 2U;
        }

        // How many parts a box that does not fit takes, one of those sides up.
        int piecesWithUp(const BuildVolume& volume, const Vec3& size, double reach, std::span<const std::size_t> sides)
        {
            // The rectangles that fit on the bed: itself, or several inscribed in a disc.
            std::vector<Vec2> beds;
            if (volume.shape == BedShape::Rectangular)
                beds.push_back({volume.width, volume.depth});
            else
                for (int degrees = 15; degrees <= 45; degrees += 10)
                    beds.push_back({volume.width * std::cos(radians(degrees)), volume.width * std::sin(radians(degrees))});

            int fewest = std::numeric_limits<int>::max();
            for (const auto& bed : beds)
                for (const std::size_t up : sides)
                {
                    const double a      = size[(up + 1) % 3];
                    const double b      = size[(up + 2) % 3];
                    const int    levels = piecesAlong(size[up], volume.height, reach);
                    fewest              = std::min({fewest, levels * piecesAlong(a, bed.x, reach) * piecesAlong(b, bed.y, reach),
                                                    levels * piecesAlong(b, bed.x, reach) * piecesAlong(a, bed.y, reach)});
                }
            return std::max(fewest, 2); // it does not fit
        }

        // Drops most of the points that are not on the hull: those well inside
        // the octagon of the furthest ones in eight directions.
        void dropInside(std::vector<Vec2>& points)
        {
            constexpr std::array<Vec2, 8> kDirections{Vec2{1, 0}, Vec2{1, 1}, Vec2{0, 1}, Vec2{-1, 1}, Vec2{-1, 0}, Vec2{-1, -1}, Vec2{0, -1}, Vec2{1, -1}};
            std::array<Vec2, 8>           corners{};
            corners.fill(points.front());
            for (const auto& p : points)
                for (std::size_t i = 0; i < corners.size(); ++i)
                    if (dot(p, kDirections[i]) > dot(corners[i], kDirections[i]))
                        corners[i] = p;
            std::erase_if(points, [&](const Vec2& p) {
                int sides = 0;
                for (std::size_t i = 0; i < corners.size(); ++i)
                {
                    const Vec2& a = corners[i];
                    const Vec2& b = corners[(i + 1) % corners.size()];
                    if (a == b)
                        continue;
                    if (cross(b - a, p - a) <= 0.0)
                        return false; // on this side or beyond: may be on the hull
                    ++sides;
                }
                return sides >= 3;
            });
        }
    } // namespace

    bool fits(const BuildVolume& volume, const Vec3& size)
    {
        return fitsWithUp(volume, size, 0) || fitsWithUp(volume, size, 1) || fitsWithUp(volume, size, 2);
    }

    bool liesDown(const BuildVolume& volume, const Vec3& size)
    {
        return fitsWithUp(volume, size, thinnestSide(size));
    }

    int piecesNeeded(const BuildVolume& volume, const Vec3& size, double reach)
    {
        return fits(volume, size) ? 1 : piecesWithUp(volume, size, reach, std::array<std::size_t, 3>{0, 1, 2});
    }

    int piecesLyingDown(const BuildVolume& volume, const Vec3& size, double reach)
    {
        return liesDown(volume, size) ? 1 : piecesWithUp(volume, size, reach, std::array{thinnestSide(size)});
    }

    std::vector<Vec2> convexHull(std::vector<Vec2> points)
    {
        constexpr std::size_t kMany = 64; // as in a dense mesh: worth doing before sorting
        if (points.size() > kMany)
            dropInside(points);

        // Andrew's monotone chain.
        std::ranges::sort(points, [](const Vec2& a, const Vec2& b) { return std::tie(a.x, a.y) < std::tie(b.x, b.y); });
        const auto duplicates = std::ranges::unique(points);
        points.erase(duplicates.begin(), duplicates.end());
        if (points.size() < 3)
            return points;
        std::vector<Vec2> hull;
        hull.reserve(points.size() + 1);
        const auto extend = [&](const Vec2& p, std::size_t keep) {
            while (hull.size() >= keep + 2 && cross(hull[hull.size() - 1] - hull[hull.size() - 2], p - hull[hull.size() - 2]) <= 0.0)
                hull.pop_back();
            hull.push_back(p);
        };
        for (const auto& p : points)
            extend(p, 0);
        const std::size_t lower = hull.size() - 1;
        for (std::size_t i = points.size() - 1; i-- > 0;)
            extend(points[i], lower);
        hull.pop_back(); // the first point again
        return hull;
    }
} // namespace geometry::section
