#include "geometry/section/voxels.hpp"

#include "geometry/section/parallel.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <tuple>
#include <utility>

namespace geometry::section
{
    namespace
    {
        constexpr std::int32_t kLines = 3; // through each column, along X and along Y

        // Where a line goes through the surface.
        struct Crossing
        {
            std::uint32_t line   = 0;
            float         height = 0.0F; // in cells
            std::int32_t  way    = 0;    // 1 into the solid, -1 out of it
        };

        using Crossings = std::vector<Crossing>;

        // Which side of a -> b a point is on. The same up to the sign for b -> a, to the last bit:
        // a line through an edge is in one of its two triangles, not in both nor in neither.
        double sideOf(const Vec2& a, const Vec2& b, const Vec2& p)
        {
            if (std::tie(b.x, b.y) < std::tie(a.x, a.y))
                return -cross(a - b, p - b);
            return cross(b - a, p - a);
        }

        bool isWithin(double side, const Vec2& a, const Vec2& b)
        {
            return side > 0.0 || (side == 0.0 && (b.y < a.y || (b.y == a.y && b.x < a.x)));
        }

        std::int32_t firstFrom(double from)
        {
            return static_cast<std::int32_t>(std::max(std::ceil(from), 0.0));
        }

        std::int32_t lastTo(double to, std::int32_t most)
        {
            return static_cast<std::int32_t>(std::min(std::floor(to), static_cast<double>(most - 1)));
        }

        // The lines going through the grid along one of its axes, row after row: number x of a row goes through (x, y), in lines. For
        // them, that axis goes up, and the two others, in the same order, are x and y.
        struct Lines
        {
            std::size_t  up = 2;
            Vec3         origin;
            double       perCell = 1.0;
            std::int32_t width   = 0; // how many
            std::int32_t depth   = 0;

            Lines(const Voxels& voxels, std::size_t axis)
                : up(axis)
                , origin(turned(voxels.origin))
                , perCell(1.0 / voxels.cell)
                , width(voxels.size.at((axis + 1) % 3) * kLines)
                , depth(voxels.size.at((axis + 2) % 3) * kLines)
            { }

            [[nodiscard]] Vec3 turned(const Vec3& p) const
            {
                return {p[(up + 1) % 3], p[(up + 2) % 3], p[up]};
            }

            // The other way.
            [[nodiscard]] Voxels::Cell turnedBack(std::int32_t x, std::int32_t y, std::int32_t z) const
            {
                Voxels::Cell place{};
                place.at((up + 1) % 3) = x;
                place.at((up + 2) % 3) = y;
                place.at(up)           = z;
                return place;
            }

            // Where they go through a triangle.
            void cross(const std::array<Vec3, 3>& corners, Crossings& found) const
            {
                std::array<Vec2, 3>   flat{}; // in lines
                std::array<double, 3> height{};
                for (std::size_t c = 0; c < 3; ++c)
                {
                    const Vec3 p = (turned(corners[c]) - origin) * perCell;
                    flat[c]      = {p.x * kLines - 0.5, p.y * kLines - 0.5};
                    height[c]    = p.z;
                }
                const auto [left, right] = std::minmax({flat[0].x, flat[1].x, flat[2].x});
                const auto [front, back] = std::minmax({flat[0].y, flat[1].y, flat[2].y});
                const std::int32_t fromX = firstFrom(left);
                const std::int32_t toX   = lastTo(right, width);
                const std::int32_t fromY = firstFrom(front);
                const std::int32_t toY   = lastTo(back, depth);
                if (fromX > toX || fromY > toY) // most triangles of a fine mesh
                    return;
                const double area = section::cross(flat[1] - flat[0], flat[2] - flat[0]);
                if (area == 0.0)
                    return;
                if (area < 0.0) // seen from below: counter-clockwise again
                {
                    std::swap(flat[1], flat[2]);
                    std::swap(height[1], height[2]);
                }
                for (std::int32_t y = fromY; y <= toY; ++y)
                    for (std::int32_t x = fromX; x <= toX; ++x)
                    {
                        const Vec2   p{static_cast<double>(x), static_cast<double>(y)};
                        const double a = sideOf(flat[1], flat[2], p);
                        const double b = sideOf(flat[2], flat[0], p);
                        const double c = sideOf(flat[0], flat[1], p);
                        if (!isWithin(a, flat[1], flat[2]) || !isWithin(b, flat[2], flat[0]) || !isWithin(c, flat[0], flat[1]))
                            continue;
                        found.push_back({static_cast<std::uint32_t>(y) * static_cast<std::uint32_t>(width) + static_cast<std::uint32_t>(x),
                                         static_cast<float>((a * height[0] + b * height[1] + c * height[2]) / (a + b + c)), area > 0.0 ? -1 : 1});
                    }
            }

            // Adds what is solid along one of them, between two heights.
            void fill(Voxels& voxels, std::uint32_t line, float from, float to) const
            {
                constexpr float kShare = 1.0F / static_cast<float>(kLines * kLines);
                const auto      x      = static_cast<std::int32_t>(line % static_cast<std::uint32_t>(width)) / kLines;
                const auto      y      = static_cast<std::int32_t>(line / static_cast<std::uint32_t>(width)) / kLines;
                const auto      low    = std::clamp(static_cast<std::int32_t>(std::floor(from)), 0, voxels.size[2] - 1);
                const auto      high   = std::clamp(static_cast<std::int32_t>(std::floor(to)), 0, voxels.size[2] - 1);
                for (std::int32_t z = low; z <= high; ++z)
                {
                    const float bottom = std::max(from, static_cast<float>(z));
                    const float top    = std::min(to, static_cast<float>(z + 1));
                    float&      share  = voxels.filled[voxels.index({x, y, z})];
                    share              = std::min(share + std::max(top - bottom, 0.0F) * kShare, 1.0F);
                }
            }

            // Calls body(third, share) with each third of a cube it goes through between two heights; thirds are counted through the grid.
            template <typename Body>
            void forThirds(const Voxels& voxels, std::uint32_t line, float from, float to, const Body& body) const
            {
                static_assert(kLines == 3); // one line for each
                const auto  x    = static_cast<std::int32_t>(line % static_cast<std::uint32_t>(width));
                const auto  y    = static_cast<std::int32_t>(line / static_cast<std::uint32_t>(width));
                const float low  = from * 3.0F;
                const float high = to * 3.0F;
                const auto  last = std::min(static_cast<std::int32_t>(std::floor(high)), voxels.size.at(up) * 3 - 1);
                for (std::int32_t z = std::max(static_cast<std::int32_t>(std::floor(low)), 0); z <= last; ++z)
                    body(turnedBack(x, y, z), std::max(std::min(high, static_cast<float>(z + 1)) - std::max(low, static_cast<float>(z)), 0.0F));
            }
        };

        // Calls body(line, from, to) with each stretch of a line that is in the mesh.
        template <typename Body>
        void forSolid(const Lines& lines, const Mesh& mesh, const Monitor& monitor, const Body& body)
        {
            auto crossings = gather(
                monitor, mesh.triangles.size(), Crossings{}, [&](Crossings& found, std::size_t i) { lines.cross(mesh.corners(mesh.triangles[i]), found); },
                [](Crossings& all, const Crossings& more) { all.insert(all.end(), more.begin(), more.end()); });
            std::ranges::sort(crossings, {}, [](const Crossing& c) { return std::tuple{c.line, c.height, -c.way}; });

            std::int32_t inside = 0; // of how many solids the line is
            float        since  = 0.0F;
            for (std::size_t i = 0; i < crossings.size(); ++i)
            {
                const Crossing& c = crossings[i];
                if (i == 0 || c.line != crossings[i - 1].line)
                    inside = 0;
                if (c.way > 0)
                {
                    if (inside == 0)
                        since = c.height;
                    ++inside;
                }
                else if (inside > 0)
                {
                    --inside;
                    if (inside == 0)
                        body(c.line, since, c.height);
                }
            }
        }
    } // namespace

    Voxels Voxels::covering(const Box3& box, double cell)
    {
        Voxels     voxels;
        const Vec3 size = box.size();
        voxels.cell     = cell;
        for (std::size_t axis = 0; axis < 3; ++axis)
            voxels.size[axis] = std::max(static_cast<std::int32_t>(std::ceil(size[axis] / cell - 1e-6)), 1);
        voxels.origin = box.center() - Vec3{static_cast<double>(voxels.size[0]), static_cast<double>(voxels.size[1]), static_cast<double>(voxels.size[2])} * (0.5 * cell);
        voxels.filled.assign(voxels.count(), 0.0F);
        return voxels;
    }

    Voxels::Cell Voxels::cellAt(std::size_t number) const noexcept
    {
        const auto width = static_cast<std::size_t>(size[0]);
        const auto depth = static_cast<std::size_t>(size[1]);
        return {static_cast<std::int32_t>(number % width), static_cast<std::int32_t>(number / width % depth), static_cast<std::int32_t>(number / width / depth)};
    }

    Voxels Voxels::over(const Box3& box, Cell& first) const
    {
        Voxels part;
        part.cell = cell;
        Cell last{};
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const auto at = [&](double position) {
                return static_cast<std::int32_t>(std::clamp(std::floor((position - origin[axis]) / cell), 0.0, static_cast<double>(size[axis] - 1)));
            };
            first[axis]     = at(box.min[axis]);
            last[axis]      = at(box.max[axis]);
            part.size[axis] = last[axis] - first[axis] + 1;
        }
        part.origin = origin + Vec3{static_cast<double>(first[0]), static_cast<double>(first[1]), static_cast<double>(first[2])} * cell;
        part.filled.assign(part.count(), 0.0F);
        return part;
    }

    void Voxels::add(const Mesh& mesh, const Monitor& monitor)
    {
        const Lines lines(*this, 2);
        forSolid(lines, mesh, monitor, [&](std::uint32_t line, float from, float to) { lines.fill(*this, line, from, to); });
    }

    std::vector<Voxels::Thirds> Voxels::thirdsOf(const Mesh& mesh, std::span<const std::uint32_t> numbers, std::size_t cubes, const Monitor& monitor) const
    {
        std::array<std::vector<Thirds>, 3> found;
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            auto& thirds = found.at(axis);
            thirds.resize(cubes);
            const Lines lines(*this, axis);
            forSolid(lines, mesh, monitor, [&](std::uint32_t line, float from, float to) {
                lines.forThirds(*this, line, from, to, [&](const Cell& third, float solid) {
                    const auto number = numbers[index({third[0] / 3, third[1] / 3, third[2] / 3})];
                    if (number >= cubes)
                        return;
                    float& share = thirds[number].at(static_cast<std::size_t>((third[2] % 3 * 3 + third[1] % 3) * 3 + third[0] % 3));
                    share        = std::min(share + solid, 1.0F);
                });
            });
        }
        // A side across an axis is only seen where it is by the lines along that axis: others find thirds full or empty.
        auto result = std::move(found[0]);
        for (std::size_t axis = 1; axis < 3; ++axis)
            for (std::size_t i = 0; i < cubes; ++i)
                std::ranges::transform(result[i], found.at(axis)[i], result[i].begin(), [](float a, float b) { return std::abs(b - 0.5F) < std::abs(a - 0.5F) ? b : a; });
        return result;
    }
} // namespace geometry::section
