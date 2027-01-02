#include "geometry/section/polygon.hpp"
#include "geometry/section/raster.hpp"

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <map>
#include <numbers>
#include <numeric>
#include <random>
#include <utility>
#include <vector>

using namespace geometry::section;
using Catch::Approx;

namespace
{
    struct Shape2d
    {
        std::vector<Vec2> points;
        Region            region;

        // Adds an outline: counter-clockwise points for the outer one, clockwise for holes.
        void add(const std::vector<Vec2>& outline, bool hole)
        {
            Loop loop(outline.size());
            std::iota(loop.begin(), loop.end(), static_cast<std::uint32_t>(points.size()));
            points.insert(points.end(), outline.begin(), outline.end());
            region.area += signedArea(points, loop);
            if (hole)
                region.holes.push_back(std::move(loop));
            else
                region.outer = std::move(loop);
        }
    };

    std::vector<Vec2> square(double x, double y, double side)
    {
        return {{x, y}, {x + side, y}, {x + side, y + side}, {x, y + side}};
    }

    std::vector<Vec2> reversed(std::vector<Vec2> outline)
    {
        std::ranges::reverse(outline);
        return outline;
    }

    double areaOf(const std::vector<Vec2>& points, const std::vector<std::array<std::uint32_t, 3>>& triangles)
    {
        double sum = 0.0;
        for (const auto& t : triangles)
            sum += cross(points[t[1]] - points[t[0]], points[t[2]] - points[t[0]]) / 2.0;
        return sum;
    }

    bool anyTurnedOver(const std::vector<Vec2>& points, const std::vector<std::array<std::uint32_t, 3>>& triangles)
    {
        return std::ranges::any_of(triangles, [&](const auto& t) { return cross(points[t[1]] - points[t[0]], points[t[2]] - points[t[0]]) < -1e-7; });
    }

    // Whether the triangles' edges, inner ones cancelling out, are exactly the region's.
    bool usesEachEdgeOnce(const Region& region, const std::vector<std::array<std::uint32_t, 3>>& triangles)
    {
        std::map<std::pair<std::uint32_t, std::uint32_t>, int> balance;
        const auto                                             count = [&](std::uint32_t a, std::uint32_t b, int by) {
            balance[{std::min(a, b), std::max(a, b)}] += a < b ? by : -by;
        };
        for (const auto& t : triangles)
            for (std::size_t i = 0; i < 3; ++i)
                count(t[i], t[(i + 1) % 3], 1);
        const auto outline = [&](const Loop& loop) {
            for (std::size_t i = 0; i < loop.size(); ++i)
                count(loop[i], loop[(i + 1) % loop.size()], -1);
        };
        outline(region.outer);
        for (const auto& hole : region.holes)
            outline(hole);
        return std::ranges::all_of(balance, [](const auto& e) { return e.second == 0; });
    }

    void checkTriangulation(const Shape2d& shape)
    {
        const auto  triangles = triangulate(shape.points, shape.region);
        std::size_t points    = shape.region.outer.size();
        for (const auto& hole : shape.region.holes)
            points += hole.size() + 2;
        CHECK(triangles.size() == points - 2);
        CHECK(usesEachEdgeOnce(shape.region, triangles));
        CHECK(areaOf(shape.points, triangles) == Approx(shape.region.area));
        CHECK_FALSE(anyTurnedOver(shape.points, triangles));
    }
} // namespace

TEST_CASE("Section polygon: triangulating simple outlines", "[geometry][section]")
{
    Shape2d shape;
    SECTION("a square")
    {
        shape.add(square(0, 0, 10), false);
        checkTriangulation(shape);
    }
    SECTION("points in line are kept")
    {
        shape.add({{0, 0}, {2, 0}, {5, 0}, {10, 0}, {10, 3}, {10, 10}, {7, 10}, {0, 10}, {0, 5}}, false);
        checkTriangulation(shape);
    }
    SECTION("an L")
    {
        shape.add({{0, 0}, {10, 0}, {10, 2}, {2, 2}, {2, 10}, {0, 10}}, false);
        checkTriangulation(shape);
    }
    SECTION("two points at the same place")
    {
        shape.add({{0, 0}, {10, 0}, {10, 0}, {10, 10}, {0, 10}, {0, 10}}, false);
        checkTriangulation(shape);
    }
    SECTION("a clockwise outline gives clockwise triangles")
    {
        shape.add(reversed(square(0, 0, 10)), false);
        const auto triangles = triangulate(shape.points, shape.region);
        CHECK(usesEachEdgeOnce(shape.region, triangles));
        CHECK(areaOf(shape.points, triangles) == Approx(-100.0));
    }
}

TEST_CASE("Section polygon: triangulating around holes", "[geometry][section]")
{
    Shape2d shape;
    shape.add(square(0, 0, 100), false);
    SECTION("one")
    {
        shape.add(reversed(square(40, 40, 20)), true);
    }
    SECTION("a grid of them, in line with each other")
    {
        for (int x = 0; x < 9; ++x)
            for (int y = 0; y < 9; ++y)
                shape.add(reversed(square(5.0 + 10.0 * x, 5.0 + 10.0 * y, 5)), true);
    }
    SECTION("nested shapes: a hole in the notch of another")
    {
        shape.add(reversed({{10, 10}, {90, 10}, {90, 90}, {80, 90}, {80, 20}, {10, 20}}), true);
        shape.add(reversed(square(30, 40, 20)), true);
    }
    checkTriangulation(shape);
}

TEST_CASE("Section polygon: triangulating random stars with random holes", "[geometry][section]")
{
    std::mt19937 random(42); // NOLINT(cert-msc51-cpp): the same shapes on every run
    for (int round = 0; round < 200; ++round)
    {
        std::uniform_real_distribution<double> radius(30.0, 100.0);
        std::uniform_int_distribution<int>     corners(5, 300);
        Shape2d                                shape;
        std::vector<Vec2>                      star;
        const int                              count = corners(random);
        for (int i = 0; i < count; ++i)
        {
            const double angle = 2.0 * std::numbers::pi * i / count;
            const double r     = radius(random);
            star.push_back({r * std::cos(angle), r * std::sin(angle)});
        }
        shape.add(star, false);
        // Within the star's core: the edges never come closer than that with so many corners.
        for (int x = -1; x <= 1; ++x)
            for (int y = -1; y <= 1; ++y)
                if (count > 40)
                {
                    std::uniform_real_distribution<double> jitter(-1.0, 1.0);
                    shape.add(reversed(square(9.0 * x + jitter(random) - 2.5, 9.0 * y + jitter(random) - 2.5, 5.0)), true);
                }
        INFO("round " << round << ", " << count << " corners");
        checkTriangulation(shape);
    }
}

TEST_CASE("Section polygon: an outline crossing itself is still closed", "[geometry][section]")
{
    Shape2d shape;
    shape.add({{0, 0}, {10, 10}, {10, 0}, {0, 10}, {-5, 5}}, false);
    CHECK(usesEachEdgeOnce(shape.region, triangulate(shape.points, shape.region)));
}

TEST_CASE("Section polygon: loops are grouped by what surrounds them", "[geometry][section]")
{
    std::vector<Vec2> points;
    std::vector<Loop> loops;
    const auto        add = [&](const std::vector<Vec2>& outline) {
        Loop loop(outline.size());
        std::iota(loop.begin(), loop.end(), static_cast<std::uint32_t>(points.size()));
        points.insert(points.end(), outline.begin(), outline.end());
        loops.push_back(std::move(loop));
    };
    add(reversed(square(10, 10, 80))); // a hole...
    add(square(0, 0, 100));            // ...of this
    add(square(20, 20, 60));           // an island in it...
    add(reversed(square(30, 30, 10))); // ...with its own hole
    add(square(200, 0, 10));           // and something else

    const auto regions = groupLoops(points, loops);
    REQUIRE(regions.size() == 3);
    CHECK(regions[0].area == Approx(10000 - 6400));
    CHECK(regions[1].area == Approx(3600 - 100));
    CHECK(regions[2].area == Approx(100));
    CHECK(regions[2].holes.empty());
}

TEST_CASE("Section raster: distances never exceed the real ones, and come close", "[geometry][section]")
{
    const Grid grid = Grid::covering({0, 0}, {40, 30}, 0.25, 1024);
    Marks      marks(grid.count(), 0);
    const Vec2 a{3.3, 4.7};
    const Vec2 b{31.2, 22.9};
    const auto segment = std::array{a, b};
    markConvex(grid, segment, marks);
    const auto distances = distanceToMarks(grid, marks);

    double largestError = 0.0;
    bool   neverMore    = true;
    for (std::size_t i = 0; i < grid.count(); ++i)
    {
        const Vec2   p    = grid.center(i);
        const double t    = std::clamp(dot(p - a, b - a) / dot(b - a, b - a), 0.0, 1.0);
        const double real = length(p - (a + (b - a) * t));
        neverMore         = neverMore && static_cast<double>(distances[i]) <= real + 1e-4;
        largestError      = std::max(largestError, real - static_cast<double>(distances[i]));
    }
    CHECK(neverMore);
    CHECK(largestError < 3.0 * grid.cell);
}

TEST_CASE("Section raster: a grid too fine for its extent gets larger cells", "[geometry][section]")
{
    const Grid grid = Grid::covering({0, 0}, {1000, 10}, 0.1, 256);
    CHECK(grid.width <= 256);
    CHECK(grid.cell > 3.0);
    CHECK(grid.center(0, 0).x < 0.0);
    CHECK(grid.center(grid.width - 1, 0).x > 1000.0);
}

TEST_CASE("Section raster: the inside of an outline", "[geometry][section]")
{
    const Grid               grid = Grid::covering({0, 0}, {20, 20}, 0.5, 1024);
    std::vector<OutlineEdge> outline;
    const auto               add = [&](const std::vector<Vec2>& points) {
        for (std::size_t i = 0; i < points.size(); ++i)
            outline.push_back({points[i], points[(i + 1) % points.size()]});
    };
    add(square(0, 0, 20));
    add(reversed(square(5, 5, 10)));
    Marks inside(grid.count(), 0);
    markInside(grid, outline, inside);
    const double area = static_cast<double>(std::ranges::count(inside, std::uint8_t{1})) * grid.cell * grid.cell;
    CHECK(area == Approx(300.0).epsilon(0.02));

    std::vector<std::int32_t> labels;
    CHECK(labelGroups(grid, inside, labels) == 1);
}

TEST_CASE("Section raster: slicing a triangle between two heights", "[geometry][section]")
{
    // A right triangle standing up: heights 0 to 10 over a length of 10.
    const std::array<Vec2, 3>   flat{Vec2{0, 0}, Vec2{10, 0}, Vec2{10, 10}};
    const std::array<double, 3> heights{0, 10, 10};
    CHECK(sliceTriangle(flat, heights, -5, 20).area() == Approx(50.0));
    CHECK(sliceTriangle(flat, heights, 0, 5).area() == Approx(12.5));
    CHECK(sliceTriangle(flat, heights, 5, 10).area() == Approx(37.5));
    CHECK(sliceTriangle(flat, heights, 11, 20).size == 0);
}
