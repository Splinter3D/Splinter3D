#include "infill.hpp"

#include "geometry/slicing/fill.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <numbers>
#include <utility>

namespace geometry::slicing
{
    namespace
    {
        using section::Vec2;
        using Lines = std::vector<std::vector<Vec2>>;

        constexpr double kPi = std::numbers::pi;

        // Parallel lines, for patterns made of several directions of them.
        struct Family
        {
            double angle = 0.0;
            double shift = 0.0; // across them, mm
        };

        Lines familiesIn(const Region& region, std::initializer_list<Family> families, double spacing)
        {
            Lines lines;
            for (const Family& family : families)
                std::ranges::move(linesIn(region, family.angle, spacing, false, family.shift), std::back_inserter(lines));
            return lines;
        }

        // What of lines drawn all over the place is in a region.
        Lines partsIn(const Region& region, const Lines& everywhere)
        {
            Region drawn(everywhere.size());
            std::ranges::transform(everywhere, drawn.begin(), [](const std::vector<Vec2>& line) {
                Clipper2Lib::Path64 path(line.size());
                std::ranges::transform(line, path.begin(), toUnits);
                return path;
            });
            const Region inside = within(drawn, region);
            Lines        lines(inside.size());
            std::ranges::transform(inside, lines.begin(), [](const Clipper2Lib::Path64& path) {
                std::vector<Vec2> line(path.size());
                std::ranges::transform(path, line.begin(), toMillimeters);
                return line;
            });
            return lines;
        }

        // Whole steps from before a region starts to after it ends, counted from 0: the same for all layers.
        struct Steps
        {
            std::int64_t first = 0;
            std::int64_t last  = 0;

            Steps(std::int64_t from, std::int64_t to, double step)
                : first(static_cast<std::int64_t>(std::floor(static_cast<double>(from) / kUnits / step)))
                , last(static_cast<std::int64_t>(std::ceil(static_cast<double>(to) / kUnits / step)))
            { }
        };

        // The side of hexagons with as much plastic as asked. Each has two upright sides of its own, and two that lean, shorter as lines
        // step aside for each other.
        double sideOfHexagons(double spacing, double width)
        {
            constexpr double kArea  = 1.5 * std::numbers::sqrt3; // of one with sides of 1
            constexpr int    kSteps = 20;
            double           side   = 4.0 / kArea * spacing;
            for (int i = 0; i < kSteps; ++i)
                side = 2.0 * (side + std::hypot(std::numbers::sqrt3 / 2.0 * side - width, side / 2.0)) * spacing / (kArea * side);
            return side;
        }

        // Hexagons, each line going up between two columns of them and sharing its upright parts with the next one.
        Lines honeycombIn(const Region& region, double spacing, double width)
        {
            const double              side   = sideOfHexagons(spacing, width);
            const double              across = std::numbers::sqrt3 * side;
            const Clipper2Lib::Rect64 area   = Clipper2Lib::GetBounds(region);
            const Steps               columns(area.left, area.right, across);
            const Steps               rows(area.top, area.bottom, 1.5 * side);
            Lines                     lines;
            for (auto column = columns.first - 1; column <= columns.last + 1; ++column)
                for (const double way : {1.0, -1.0}) // one leans right, one left: side by side where they meet
                {
                    auto& line = lines.emplace_back();
                    for (auto row = rows.first - 1; row <= rows.last; ++row)
                    {
                        const double out = row % 2 == 0 ? width / 2.0 : (across - width) / 2.0;
                        const double x   = static_cast<double>(column) * across + way * out;
                        const double y   = static_cast<double>(row) * 1.5 * side;
                        line.insert(line.end(), {{x, y}, {x, y + side}});
                    }
                }
            return partsIn(region, lines);
        }

        // A gyroid is where sin x cos y + sin y cos z + sin z cos x = 0. At one
        // height, that is two curves for every turn. They go along x if cos z is
        // larger than sin z, and along y if not: each has one point for every
        // place along its way then, and never stops. This is where the two are there.
        std::array<double, 2> gyroidAt(double along, double z, bool isAlongX)
        {
            const double sine   = std::sin(z);
            const double cosine = std::cos(z);
            if (isAlongX)
            {
                const double middle = std::atan2(cosine, std::sin(along));
                const double away   = std::acos(std::clamp(-std::cos(along) * sine / std::hypot(std::sin(along), cosine), -1.0, 1.0));
                return {middle - away, middle + away};
            }
            const double middle = -std::atan2(sine, std::cos(along));
            const double away   = std::asin(std::clamp(-std::sin(along) * cosine / std::hypot(std::cos(along), sine), -1.0, 1.0));
            return {middle + away, middle + kPi - away};
        }

        Lines gyroidIn(const Region& region, double spacing, double height)
        {
            constexpr double          kLength    = 2.4586; // of its lines in a square of one turn, on average over the heights, in turns
            constexpr double          kTolerance = 0.05;   // mm
            const double              turn       = kLength * spacing;
            const double              z          = 2.0 * kPi * height / turn;
            const bool                isAlongX   = std::abs(std::cos(z)) >= std::abs(std::sin(z));
            const Clipper2Lib::Rect64 area       = Clipper2Lib::GetBounds(region);
            // Curves are sharpest at quarters of a turn: a point is always there.
            const double points = 4.0 * std::ceil(std::max(std::sqrt(kPi / 4.0 * turn / kTolerance), 8.0) / 4.0);
            const Steps  along  = isAlongX ? Steps(area.left, area.right, turn / points) : Steps(area.top, area.bottom, turn / points);
            const Steps  across = isAlongX ? Steps(area.top, area.bottom, turn) : Steps(area.left, area.right, turn);
            const auto   curves = static_cast<std::size_t>(across.last - across.first + 4); // those of a turn can be over one away from it
            Lines        lines(2 * curves);
            for (auto i = along.first; i <= along.last; ++i)
            {
                const double way    = static_cast<double>(i) * turn / points;
                const auto   places = gyroidAt(2.0 * kPi * static_cast<double>(i) / points, z, isAlongX);
                for (std::size_t line = 0; line < lines.size(); ++line)
                {
                    const double there = (places.at(line % 2) / (2.0 * kPi) + static_cast<double>(across.first + static_cast<std::int64_t>(line / 2) - 2)) * turn;
                    lines[line].push_back(isAlongX ? Vec2{way, there} : Vec2{there, way});
                }
            }
            return partsIn(region, lines);
        }

        // Around the region, further and further in.
        Lines ringsIn(const Region& region, double spacing)
        {
            Lines rings;
            for (Region left = grown(region, -spacing / 2.0); !left.empty(); left = grown(left, -spacing))
                std::ranges::transform(left, std::back_inserter(rings), [](const Clipper2Lib::Path64& path) {
                    std::vector<Vec2> ring(path.size());
                    std::ranges::transform(path, ring.begin(), toMillimeters);
                    return ring;
                });
            return rings;
        }

        Lines linesOf(const Region& region, const Infill& infill)
        {
            constexpr double kDiagonal = kPi / 4.0;
            constexpr double kThird    = kPi / 3.0;
            const double     spacing   = infill.width / infill.share; // with one direction of lines; each of several has its share of them
            switch (infill.pattern)
            {
                case Pattern::Grid:
                    return familiesIn(region, {{kDiagonal, 0.0}, {3.0 * kDiagonal, 0.0}}, 2.0 * spacing);
                case Pattern::Triangles: // shifted for the three to meet
                    return familiesIn(region, {{0.0, 0.0}, {kThird, 1.5 * spacing}, {2.0 * kThird, 0.0}}, 3.0 * spacing);
                case Pattern::Cubic: // the sides of cubes that stand on a corner
                {
                    const double shift = infill.height / std::numbers::sqrt2;
                    return familiesIn(region, {{0.0, shift}, {2.0 * kThird, shift}, {4.0 * kThird, shift}}, 3.0 * spacing);
                }
                case Pattern::Honeycomb:
                    return honeycombIn(region, spacing, infill.width);
                case Pattern::Gyroid:
                    return gyroidIn(region, spacing, infill.height);
                case Pattern::Concentric:
                    return ringsIn(region, spacing);
                case Pattern::Lines:
                default:
                    return linesIn(region, infill.layer % 2 == 0 ? kDiagonal : 3.0 * kDiagonal, spacing, false);
            }
        }
    } // namespace

    std::vector<ToolPath> infillIn(const Region& region, const Infill& infill)
    {
        std::vector<ToolPath> paths;
        if (region.empty() || infill.share <= 0.0)
            return paths;
        auto lines = linesOf(region, infill);
        paths.reserve(lines.size());
        std::ranges::transform(lines, std::back_inserter(paths), [&](auto& line) { return ToolPath{std::move(line), Kind::Infill, infill.pattern == Pattern::Concentric, infill.width}; });
        return paths;
    }
} // namespace geometry::slicing
