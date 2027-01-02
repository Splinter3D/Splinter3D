#include "geometry/section/math.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/slicing/fill.hpp"
#include "geometry/slicing/infill.hpp"
#include "geometry/slicing/infill_stiffness.hpp"
#include "geometry/slicing/slices.hpp"
#include "geometry/slicing/toolpaths.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

using Catch::Approx;
using geometry::section::Mesh;
using geometry::section::Vec2;
using geometry::section::Vec3;
using namespace geometry::slicing;
using tests::support::makeBox;

namespace
{
    double lengthOf(const ToolPath& path)
    {
        double sum = path.isClosed ? length(path.points.front() - path.points.back()) : 0.0;
        for (std::size_t i = 1; i < path.points.size(); ++i)
            sum += length(path.points[i] - path.points[i - 1]);
        return sum;
    }

    // Of plastic, in mm3, of all kinds or of one.
    double plasticOf(const std::vector<Layer>& layers, double height, const std::vector<Kind>& kinds)
    {
        double sum = 0.0;
        for (const auto& layer : layers)
            for (const auto& path : layer.paths)
                if (std::ranges::find(kinds, path.kind) != kinds.end())
                    sum += lengthOf(path) * path.width * height;
        return sum;
    }

    const std::vector<Kind> kModel{Kind::InnerWall, Kind::OuterWall, Kind::Bridge, Kind::Solid, Kind::Infill};

    bool has(const Layer& layer, Kind kind)
    {
        return std::ranges::any_of(layer.paths, [&](const ToolPath& path) { return path.kind == kind; });
    }

    // A table: a top of 40 x 40 x 4 mm on a leg of 10 x 10 x 20 mm.
    std::vector<Mesh> table()
    {
        return {makeBox({15, 15, 0}, {25, 25, 20}), makeBox({0, 0, 20}, {40, 40, 24})};
    }
} // namespace

TEST_CASE("slicesOf: a layer is what the model is halfway up it", "[unit][geometry][slicing]")
{
    const std::vector<Mesh> boxes{makeBox({0, 0, 0}, {10, 20, 5}), makeBox({5, 5, 0}, {30, 10, 2})};
    const auto              slices = slicesOf(boxes, 0.2, {});
    REQUIRE(slices.size() == 25);
    CHECK(areaOf(slices[0]) == Approx(300.0)); // one: what they share counts once
    CHECK(areaOf(slices[9]) == Approx(300.0));
    CHECK(areaOf(slices[10]) == Approx(200.0));
    CHECK(areaOf(slices[24]) == Approx(200.0));
}

TEST_CASE("slicesOf: cavities are holes, and gaps are closed", "[unit][geometry][slicing]")
{
    std::vector<Mesh> meshes{makeBox({0, 0, 0}, {10, 10, 10})};
    Mesh              cavity = makeBox({3, 3, 3}, {7, 7, 7});
    for (auto& triangle : cavity.triangles)
        std::swap(triangle.v[1], triangle.v[2]); // it faces inwards
    meshes.push_back(cavity);
    CHECK(areaOf(slicesOf(meshes, 1.0, {})[5]) == Approx(84.0));

    Mesh open = makeBox({0, 0, 0}, {10, 10, 10});
    open.triangles.erase(open.triangles.begin() + 4); // a side or an end: an edge is missing in some layers
    for (const auto& slice : slicesOf(std::vector{open}, 1.0, {}))
    {
        CHECK(areaOf(slice) > 49.0);
        CHECK(areaOf(slice) <= 100.01);
    }
}

TEST_CASE("linesIn: lines fill a region and stay in it", "[unit][geometry][slicing]")
{
    const Region square{{toUnits({0, 0}), toUnits({20, 0}), toUnits({20, 20}), toUnits({0, 20})}};
    const Region hole{{toUnits({8, 8}), toUnits({8, 12}), toUnits({12, 12}), toUnits({12, 8})}};
    const Region region = without(square, hole);
    for (const double angle : {0.0, std::numbers::pi / 4.0, 2.0})
    {
        double sum = 0.0;
        for (const auto& line : linesIn(region, angle, 0.5, false))
        {
            REQUIRE(line.size() == 2);
            sum += length(line[1] - line[0]);
            const Vec2 middle = (line[0] + line[1]) * 0.5;
            CHECK_FALSE((middle.x > 8.01 && middle.x < 11.99 && middle.y > 8.01 && middle.y < 11.99));
        }
        CHECK(sum * 0.5 == Approx(400.0 - 16.0).epsilon(0.02));
    }
    // A bridge goes the short way.
    const Region gap{{toUnits({0, 0}), toUnits({50, 0}), toUnits({50, 10}), toUnits({0, 10})}};
    CHECK(shortestWayAcross(gap) == Approx(std::numbers::pi / 2.0));
}

TEST_CASE("toolPaths: a solid model takes its volume of plastic", "[unit][geometry][slicing]")
{
    const std::vector<Mesh> box{makeBox({0, 0, 0}, {30, 20, 6})};
    SliceOptions            options;
    options.infill    = 1.0;
    const auto layers = toolPaths(box, options, {});
    REQUIRE(layers.size() == 30);
    CHECK(layers.back().top == Approx(6.0));
    CHECK(plasticOf(layers, options.layer, kModel) == Approx(30.0 * 20.0 * 6.0).epsilon(0.015));
    for (const auto& layer : layers)
        for (const auto& path : layer.paths)
            for (const auto& point : path.points)
                if (path.kind != Kind::Skirt)
                {
                    CHECK(point.x > 0.2);
                    CHECK(point.x < 29.8);
                }
}

TEST_CASE("toolPaths: the inside is sparse, but not under the top nor over the bottom", "[unit][geometry][slicing]")
{
    const std::vector<Mesh> box{makeBox({0, 0, 0}, {30, 30, 10})};
    const auto              layers = toolPaths(box, {}, {});
    REQUIRE(layers.size() == 50);
    for (std::size_t i = 0; i < layers.size(); ++i)
    {
        CAPTURE(i);
        const bool isShell = i < 4 || i >= 46; // 0.8 mm
        CHECK(has(layers[i], Kind::Solid) == isShell);
        CHECK(has(layers[i], Kind::Infill) == !isShell);
        CHECK(std::ranges::count(layers[i].paths, Kind::OuterWall, &ToolPath::kind) == 1);
        CHECK(std::ranges::count(layers[i].paths, Kind::InnerWall, &ToolPath::kind) == 2);
    }
    CHECK(has(layers[0], Kind::Skirt));
    CHECK_FALSE(has(layers[1], Kind::Skirt));
}

TEST_CASE("toolPaths: each pattern has as much plastic as asked, inside", "[unit][geometry][slicing][infill]")
{
    const std::vector<Mesh> box{makeBox({0, 0, 0}, {60, 60, 24})};
    SliceOptions            options;
    options.layer = 0.3;
    for (const auto pattern : {Pattern::Lines, Pattern::Grid, Pattern::Triangles, Pattern::Cubic, Pattern::Honeycomb, Pattern::Gyroid, Pattern::Concentric})
    {
        CAPTURE(static_cast<int>(pattern));
        options.pattern     = pattern;
        const auto   layers = toolPaths(box, options, {});
        const double side   = 60.0 - 6.0 * options.line;
        const auto   sparse = std::ranges::count_if(layers, [](const Layer& layer) { return has(layer, Kind::Infill); });
        CHECK(sparse == 80 - 6);
        CHECK(plasticOf(layers, options.layer, {Kind::Infill}) == Approx(0.2 * side * side * options.layer * static_cast<double>(sparse)).epsilon(0.05));
        bool isInside = true;
        for (const auto& layer : layers)
            for (const auto& path : layer.paths)
                for (const auto& point : path.points)
                    isInside = isInside && (path.kind != Kind::Infill || (point.x > 1.0 && point.x < 59.0 && point.y > 1.0 && point.y < 59.0));
        CHECK(isInside);
    }
}

TEST_CASE("infillIn: a gyroid is where its equation says, at any height", "[unit][geometry][slicing][infill]")
{
    const Region square{{toUnits({-20, -20}), toUnits({20, -20}), toUnits({20, 20}), toUnits({-20, 20})}};
    const double turn = 2.4586 * 0.45 / 0.2;
    for (std::size_t layer = 0; layer < 30; ++layer)
    {
        CAPTURE(layer);
        const double height = 0.2 * static_cast<double>(layer);
        const auto   paths  = infillIn(square, {Pattern::Gyroid, 0.2, 0.45, layer, height});
        REQUIRE(paths.size() > 10);
        double off = 0.0;
        for (const auto& path : paths)
            for (const auto& point : path.points)
            {
                const double k = 2.0 * std::numbers::pi / turn;
                const double z = k * height;
                off            = std::max(off, std::abs(std::sin(k * point.x) * std::cos(k * point.y) + std::sin(k * point.y) * std::cos(z) + std::sin(z) * std::cos(k * point.x)));
            }
        CHECK(off < 0.15); // where the edge cuts a line, between two of its points
    }
    CHECK(infillIn(square, {Pattern::Gyroid, 0.0, 0.45, 0, 0.2}).empty());
    CHECK(infillIn({}, {Pattern::Honeycomb, 0.2, 0.45, 0, 0.2}).empty());
}

TEST_CASE("stiffnessOf: from nothing to solid, upright and sideways", "[unit][geometry][slicing][infill]")
{
    for (const auto pattern : {Pattern::Lines, Pattern::Grid, Pattern::Triangles, Pattern::Cubic, Pattern::Honeycomb, Pattern::Gyroid, Pattern::Concentric})
    {
        CHECK(stiffnessOf(pattern, 0.0).pulledUp() == 0.0);
        CHECK(stiffnessOf(pattern, 0.0).pulledAside() == 0.0);
        CHECK(stiffnessOf(pattern, 1.0).pulledUp() == Approx(1.0));
        CHECK(stiffnessOf(pattern, 1.0).pulledAside() == Approx(1.0));
        for (int percent = 5; percent <= 100; percent += 5)
        {
            const auto less = stiffnessOf(pattern, percent / 100.0 - 0.05);
            const auto more = stiffnessOf(pattern, percent / 100.0);
            for (const auto pulled : {&geometry::section::LayeredStiffness::pulledUp, &geometry::section::LayeredStiffness::pulledAside})
            {
                CHECK((more.*pulled)() > (less.*pulled)());
                CHECK((more.*pulled)() <= 1.08 * percent / 100.0); // never more than its share, but for what each was measured at
            }
        }
    }
    // Upright walls hold as much as there is of them, upright.
    for (const auto pattern : {Pattern::Grid, Pattern::Triangles, Pattern::Honeycomb})
        CHECK(stiffnessOf(pattern, 0.2).pulledUp() == Approx(0.19).epsilon(0.05));
    // Gyroid gives nearly the same way in every direction, and lines hardly hold from one layer to the next.
    const auto gyroid = stiffnessOf(Pattern::Gyroid, 0.2);
    CHECK(gyroid.pulledUp() < 1.6 * gyroid.pulledAside());
    CHECK(stiffnessOf(Pattern::Lines, 0.2).pulledUp() < 0.25 * stiffnessOf(Pattern::Grid, 0.2).pulledUp());
    CHECK(stiffnessOf(Pattern::Triangles, 0.2).pulledAside() > stiffnessOf(Pattern::Lines, 0.2).pulledAside());
}

TEST_CASE("toolPaths: lines say which model they are for", "[unit][geometry][slicing]")
{
    const auto apart = [](double gap) { return std::vector<Mesh>{makeBox({0, 0, 0}, {20, 20, 4}), makeBox({20 + gap, 0, 0}, {40 + gap, 20, 4})}; };
    for (const auto& layer : toolPaths(apart(20.0), {}, {}))
        for (const auto& path : layer.paths)
            REQUIRE(path.model == (path.points.front().x < 30.0 ? 0U : 1U));
    const auto close = toolPaths(apart(2.0), {}, {});
    for (const auto& path : close.front().paths)
        CHECK((path.model == kNoModel) == (path.kind == Kind::Skirt)); // around both
}

TEST_CASE("toolPaths: walls too thin for two lines have less plastic, and none when thinner than one", "[unit][geometry][slicing]")
{
    SliceOptions options;
    options.infill = 1.0;
    for (const double thick : {0.6, 0.7, 0.8})
    {
        CAPTURE(thick);
        const auto layers = toolPaths(std::vector{makeBox({0, 0, 0}, {30, thick, 2})}, options, {});
        CHECK(plasticOf(layers, options.layer, kModel) == Approx(30.0 * thick * 2.0).epsilon(0.12));
        CHECK(layers[5].lost < 0.01 * layers[5].area);
    }
    const auto lost = toolPaths(std::vector{makeBox({0, 0, 0}, {30, 0.3, 2})}, options, {});
    CHECK(plasticOf(lost, options.layer, kModel) == 0.0);
    CHECK(lost[5].lost == Approx(lost[5].area));
}

TEST_CASE("toolPaths: what hangs over is bridged, or held up", "[unit][geometry][slicing]")
{
    SliceOptions options;
    const auto   bare = toolPaths(table(), options, {});
    CHECK(plasticOf(bare, options.layer, {Kind::Support}) == 0.0);
    CHECK(has(bare[100], Kind::Bridge));
    CHECK_FALSE(has(bare[50], Kind::Bridge));

    options.supports  = true;
    const auto layers = toolPaths(table(), options, {});
    CHECK(has(layers[0], Kind::Support));
    CHECK(has(layers[98], Kind::Support));
    CHECK_FALSE(has(layers[99], Kind::Support)); // a gap, to break it off
    CHECK_FALSE(has(layers[100], Kind::Support));
    for (const auto& path : layers[50].paths)
        if (path.kind == Kind::Support)
            for (const auto& point : path.points) // beside the leg
                CHECK((point.x < 14.5 || point.x > 25.5 || point.y < 14.5 || point.y > 25.5));
}

TEST_CASE("toolPaths: a brim goes around the first layer only", "[unit][geometry][slicing]")
{
    SliceOptions options;
    options.brim      = 5.0;
    const auto layers = toolPaths(std::vector{makeBox({0, 0, 0}, {10, 10, 2})}, options, {});
    CHECK(std::ranges::count(layers[0].paths, Kind::Brim, &ToolPath::kind) == 11);
    CHECK_FALSE(has(layers[0], Kind::Skirt));
    CHECK_FALSE(has(layers[1], Kind::Brim));
}

TEST_CASE("toolPaths: stops when asked to", "[unit][geometry][slicing]")
{
    geometry::section::Monitor monitor;
    monitor.cancelled = [] { return true; };
    CHECK_THROWS_AS(toolPaths(table(), {}, monitor), geometry::section::Cancelled);
}
