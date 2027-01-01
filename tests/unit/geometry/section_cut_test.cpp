#include "geometry/section/cut.hpp"
#include "geometry/section/error.hpp"
#include "geometry/section/joint.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cmath>
#include <numbers>
#include <random>
#include <utility>
#include <vector>

using namespace geometry::section;
using Catch::Approx;
using tests::support::combine;
using tests::support::insideOut;
using tests::support::makeBox;
using tests::support::makeSphere;
using tests::support::makeTorus;

namespace
{
    // Area of the flat face a cut left on a half.
    double faceArea(const Mesh& mesh, std::int32_t cut)
    {
        double sum = 0.0;
        for (const auto& t : mesh.triangles)
            if (t.cut == cut)
            {
                const auto c = mesh.corners(t);
                sum += length(cross(c[1] - c[0], c[2] - c[0])) / 2.0;
            }
        return sum;
    }

    // Splits, and checks what must hold for any closed mesh and any plane.
    Halves checkedSplit(const Mesh& mesh, const Plane& plane)
    {
        const auto halves = split(mesh, plane, 7);
        CHECK(halves.closed);
        CHECK((halves.below.triangles.empty() || isClosed(halves.below)));
        CHECK((halves.above.triangles.empty() || isClosed(halves.above)));
        CHECK(volumeOf(halves.below) + volumeOf(halves.above) == Approx(volumeOf(mesh)));
        CHECK(faceArea(halves.below, 7) == Approx(faceArea(halves.above, 7)));
        return halves;
    }
} // namespace

TEST_CASE("Section mesh: volume, closedness and welding", "[geometry][section]")
{
    auto box = makeBox({1, 2, 3}, {11, 22, 33});
    CHECK(volumeOf(box) == Approx(6000.0));
    CHECK(isClosed(box));
    CHECK(openEdgeCount(box) == 0);
    CHECK(volumeOf(insideOut(box)) == Approx(-6000.0));

    // As a triangle soup (no shared vertex), then with a triangle missing.
    Mesh soup;
    for (const auto& t : box.triangles)
    {
        const auto base = static_cast<std::uint32_t>(soup.vertices.size());
        for (const auto& p : box.corners(t))
            soup.vertices.push_back(p + Vec3{1e-7 * static_cast<double>(base), 0, 0});
        soup.triangles.push_back({{base, base + 1, base + 2}});
    }
    CHECK_FALSE(isClosed(soup));
    CHECK(repair(soup));
    CHECK(isClosed(soup));
    CHECK(soup.vertices.size() == 8);

    box.triangles.pop_back();
    CHECK_FALSE(isClosed(box));
    CHECK(openEdgeCount(box) == 3);
    CHECK_FALSE(repair(box));
}

TEST_CASE("Section mesh: repair fills the holes too small to matter", "[geometry][section]")
{
    // A fine ball: its triangles are less than a millimetre wide.
    const auto whole   = makeSphere({5, -3, 8}, 60.0, 7);
    const auto without = [&](const std::vector<std::size_t>& missing) {
        Mesh mesh = whole;
        for (const auto i : missing)
            mesh.triangles[i].v = {0, 0, 0};
        std::erase_if(mesh.triangles, [](const Triangle& t) { return t.v[0] == t.v[1]; });
        return mesh;
    };
    // One triangle; two side by side; two that only share a corner, which are two holes.
    const std::size_t middle = whole.triangles.size() / 2;
    const auto        shared = [&](std::size_t a, std::size_t b) {
        const auto& v = whole.triangles[b].v;
        return std::ranges::count_if(whole.triangles[a].v, [&](std::uint32_t corner) { return std::ranges::find(v, corner) != v.end(); });
    };
    const auto sharing = [&](std::size_t with, std::ptrdiff_t corners) {
        std::size_t i = 0;
        while (shared(with, i) != corners)
            ++i;
        return i;
    };
    const std::size_t last = whole.triangles.size() - 1;
    for (const auto& [missing, edges] : {std::pair{std::vector<std::size_t>{10}, 3}, std::pair{std::vector{middle, sharing(middle, 2)}, 4},
                                         std::pair{std::vector{last, sharing(last, 1)}, 6}})
    {
        auto holed = without(missing);
        REQUIRE(openEdgeCount(holed) == static_cast<std::size_t>(edges));
        CHECK(repair(holed));
        CHECK(isClosed(holed));
        CHECK(holed.triangles.size() == whole.triangles.size());
        CHECK(volumeOf(holed) == Approx(volumeOf(whole)).epsilon(1e-5));
    }

    // Everything around the top, 20 mm wide: a real hole, left as it is.
    std::vector<std::size_t> cap;
    for (std::size_t i = 0; i < whole.triangles.size(); ++i)
        if (whole.corners(whole.triangles[i])[0].z > 8 + 59.0)
            cap.push_back(i);
    auto       open  = without(cap);
    const auto edges = openEdgeCount(open);
    REQUIRE(edges > 0);
    CHECK_FALSE(repair(open));
    CHECK(openEdgeCount(open) == edges);
}

TEST_CASE("Section mesh: repair turns an inverted mesh right side out", "[geometry][section]")
{
    auto box = insideOut(makeBox({0, 0, 0}, {1, 1, 1}));
    CHECK(repair(box));
    CHECK(volumeOf(box) == Approx(1.0));
}

TEST_CASE("Section mesh: large triangles are cut, as little as it takes", "[geometry][section]")
{
    const auto longest = [](const Mesh& mesh) {
        double found = 0.0;
        for (const auto& t : mesh.triangles)
        {
            const auto corners = mesh.corners(t);
            for (std::size_t i = 0; i < 3; ++i)
                found = std::max(found, length(corners.at((i + 1) % 3) - corners.at(i)));
        }
        return found;
    };
    // A long bar, and a ball fine enough as it is.
    const auto fine = makeSphere({0, 0, 40}, 10);
    auto       mesh = combine({makeBox({0, 0, 0}, {200, 20, 20}), fine});
    subdivide(mesh, 5.0, 100'000);
    CHECK(longest(mesh) <= 5.0);
    CHECK(isClosed(mesh));
    CHECK(volumeOf(mesh) == Approx(200.0 * 20.0 * 20.0 + volumeOf(fine)));
    CHECK(mesh.triangles.size() > fine.triangles.size() + 1000);
    CHECK(mesh.triangles.size() < fine.triangles.size() + 10'000);

    // Within what it may make.
    auto bar = makeBox({0, 0, 0}, {200, 20, 20});
    subdivide(bar, 0.01, 500);
    CHECK(bar.triangles.size() > 100);
    CHECK(bar.triangles.size() <= 500);
    CHECK(isClosed(bar));
    bar = makeBox({0, 0, 0}, {200, 20, 20});
    subdivide(bar, 5.0, 3); // fewer than there are: left as it is
    CHECK(bar.triangles.size() == 12);
    CHECK(isClosed(bar));
}

TEST_CASE("Section mesh: conversion from and to a shape", "[geometry][section]")
{
    const auto box   = makeBox({0, 0, 0}, {10, 20, 30});
    const auto shape = toShape(box);
    CHECK(shape.triangleCount() == 12);
    const auto back = fromShape(shape);
    CHECK(back.vertices == box.vertices);
    CHECK(volumeOf(back) == Approx(6000.0));
    CHECK_THROWS_AS(fromShape(geometry::occt::Shape{}), geometry::section::SectionError);
}

TEST_CASE("Section mesh: separate solids", "[geometry][section]")
{
    SECTION("apart, largest first")
    {
        const auto solids = separate(combine({makeBox({0, 0, 0}, {1, 1, 1}), makeBox({5, 0, 0}, {8, 3, 3})}));
        REQUIRE(solids.size() == 2);
        CHECK(volumeOf(solids[0]) == Approx(27.0));
        CHECK(volumeOf(solids[1]) == Approx(1.0));
    }
    SECTION("a cavity stays with what surrounds it")
    {
        const auto solids = separate(combine({makeBox({0, 0, 0}, {10, 10, 10}), insideOut(makeBox({2, 2, 2}, {8, 8, 8}))}));
        REQUIRE(solids.size() == 1);
        CHECK(volumeOf(solids[0]) == Approx(1000.0 - 216.0));
    }
    SECTION("surfaces pushed into one another are one solid")
    {
        auto mesh = combine({makeBox({0, 0, 0}, {10, 10, 10}), makeBox({5, 5, 5}, {15, 15, 15}), makeBox({50, 0, 0}, {51, 1, 1})});
        CHECK(labelShells(mesh) == 3);
        CHECK(separate(mesh).size() == 2);
    }
}

TEST_CASE("Section cut: a box", "[geometry][section]")
{
    const auto box    = makeBox({0, 0, 0}, {10, 20, 30});
    const auto halves = checkedSplit(box, {{0, 0, 1}, 12});
    CHECK(volumeOf(halves.below) == Approx(2400.0));
    CHECK(volumeOf(halves.above) == Approx(3600.0));
    CHECK(faceArea(halves.below, 7) == Approx(200.0));
    CHECK(bounds(halves.below).max.z == Approx(12.0));
    CHECK(bounds(halves.above).min.z == Approx(12.0));
}

TEST_CASE("Section cut: a plane beside the mesh leaves it whole", "[geometry][section]")
{
    const auto box    = makeBox({0, 0, 0}, {10, 10, 10});
    const auto halves = split(box, {{1, 0, 0}, 50}, 0);
    CHECK(halves.above.triangles.empty());
    CHECK(halves.below.triangles.size() == 12);
}

TEST_CASE("Section cut: planes through vertices, edges and faces", "[geometry][section]")
{
    const auto box = makeBox({0, 0, 0}, {10, 10, 10});
    checkedSplit(box, {normalized({1, 1, 0}), 10.0 / std::numbers::sqrt2}); // along two edges
    checkedSplit(box, {normalized({1, 1, 1}), 10.0 / std::numbers::sqrt3}); // through three corners
    checkedSplit(box, {{0, 0, 1}, 0.0});                                    // in its bottom
    checkedSplit(box, {{0, 0, 1}, 10.0});                                   // in its top
    checkedSplit(makeSphere({0, 0, 0}, 10), {{0, 0, 1}, 0.0});              // through a ring of vertices
}

TEST_CASE("Section cut: random planes through a sphere and a ring", "[geometry][section]")
{
    std::mt19937                           random(7); // NOLINT(cert-msc51-cpp): the same planes on every run
    std::uniform_real_distribution<double> unit(-1.0, 1.0);
    const auto                             sphere = makeSphere({5, 5, 5}, 20);
    const auto                             ring   = makeTorus(30, 8);
    for (int i = 0; i < 60; ++i)
    {
        const Vec3 normal = normalized({unit(random), unit(random), unit(random) + 0.01});
        checkedSplit(sphere, {normal, dot(normal, {5, 5, 5}) + 15.0 * unit(random)});
        checkedSplit(ring, {normal, 25.0 * unit(random)});
    }
}

TEST_CASE("Section cut: hollow and overlapping solids", "[geometry][section]")
{
    SECTION("the face around a cavity has a hole")
    {
        auto hollow = combine({makeBox({0, 0, 0}, {20, 20, 20}), insideOut(makeBox({5, 5, 5}, {15, 15, 15}))});
        labelShells(hollow);
        const auto halves = checkedSplit(hollow, {{0, 0, 1}, 10});
        CHECK(faceArea(halves.below, 7) == Approx(400.0 - 100.0));
        CHECK(separate(halves.below).size() == 1);
    }
    SECTION("each of two overlapping solids gets its own face")
    {
        auto both = combine({makeBox({0, 0, 0}, {10, 10, 20}), makeBox({5, 5, 0}, {15, 15, 20})});
        labelShells(both);
        const auto halves = checkedSplit(both, {{0, 0, 1}, 10});
        CHECK(faceArea(halves.below, 7) == Approx(200.0));
        CHECK(separate(halves.below).size() == 1);
    }
}

TEST_CASE("Section cut: cutting a cut face again keeps every part closed", "[geometry][section]")
{
    const auto sphere = makeSphere({0, 0, 0}, 50, 5);
    double     total  = 0.0;
    for (const auto& [first, a] : {std::pair{0, split(sphere, {{0, 0, 1}, 3.0}, 0)}})
        for (const auto* half : {&a.below, &a.above})
        {
            const auto b = split(*half, {{1, 0, 0}, -2.0}, first + 1);
            for (const auto* quarter : {&b.below, &b.above})
            {
                const auto c = split(*quarter, {{0, 1, 0}, 5.0}, first + 2);
                for (const auto* eighth : {&c.below, &c.above})
                {
                    CHECK(isClosed(*eighth));
                    CHECK(faceArea(*eighth, 0) > 100.0);
                    total += volumeOf(*eighth);
                }
            }
        }
    CHECK(total == Approx(volumeOf(sphere)));
}

TEST_CASE("Section cut: an open mesh is closed as well as it can be", "[geometry][section]")
{
    auto box = makeBox({0, 0, 0}, {10, 10, 10});
    box.triangles.erase(box.triangles.begin() + 4); // half of a side
    const auto halves = split(box, {{0, 0, 1}, 5}, 0);
    CHECK_FALSE(halves.closed);
    CHECK(faceArea(halves.below, 0) == Approx(100.0));
}

TEST_CASE("Section lofts: pegs and holes on both sides of a cut", "[geometry][section]")
{
    constexpr double kHeight = 6.0;
    const auto       square  = [](double x, double y, double half) { return roundedSquare({x, y}, half, half * 0.3); };
    const Plane      plane{GENERATE(Vec3{0, 0, 1}, Vec3{1, 0, 0}, Vec3{0, 1, 0}), 0.0};
    const auto       basis     = plane.basis();
    auto             halves    = split(makeBox({-20, -20, -20}, {20, 20, 20}), plane, 0);
    const double     direction = GENERATE(1.0, -1.0); // up: pegs on the part below, holes in the one above

    std::vector<Loft> lofts;
    double            solid = 0.0;
    for (const double x : {-10.0, 0.0, 10.0})
    {
        lofts.push_back({{square(x, x / 2, 3), 0.0}, {square(x, x / 2, 3), direction * kHeight}});
        std::vector<std::uint32_t> loop(lofts.back()[0].outline.size());
        for (std::uint32_t i = 0; i < loop.size(); ++i)
            loop[i] = i;
        solid += signedArea(lofts.back()[0].outline, loop) * kHeight;
    }
    addLofts(halves.below, plane, 0, Side::Below, lofts);
    addLofts(halves.above, plane, 0, Side::Above, lofts);

    CHECK(isClosed(halves.below));
    CHECK(isClosed(halves.above));
    CHECK(volumeOf(halves.below) == Approx(32000.0 + direction * solid));
    CHECK(volumeOf(halves.above) == Approx(32000.0 - direction * solid));
    const auto top = bounds(direction > 0 ? halves.below : halves.above);
    CHECK(std::max(dot(basis.n, top.max), -dot(basis.n, top.min)) == Approx(direction > 0 ? 20.0 : 20.0));
    CHECK((direction > 0 ? dot(basis.n, top.max) : dot(basis.n, top.min)) == Approx(direction * kHeight));
}

TEST_CASE("Section lofts: refused where they do not fit", "[geometry][section]")
{
    const Plane plane{{0, 0, 1}, 0.0};
    auto        halves = split(makeBox({-20, -20, -20}, {20, 20, 20}), plane, 0);
    const auto  at     = [](double x) { return Loft{{roundedSquare({x, 0}, 3, 3), 0.0}, {roundedSquare({x, 0}, 3, 3), 5.0}}; };

    CHECK_THROWS_AS(addLofts(halves.below, plane, 0, Side::Below, std::array{at(19)}), std::invalid_argument);       // over the edge
    CHECK_THROWS_AS(addLofts(halves.below, plane, 0, Side::Below, std::array{at(0), at(2)}), std::invalid_argument); // on another
    CHECK_THROWS_AS(addLofts(halves.below, plane, 5, Side::Below, std::array{at(0)}), std::invalid_argument);        // no such cut
    CHECK(isClosed(halves.below));                                                                                   // left as it was
    addLofts(halves.below, plane, 0, Side::Below, std::array{at(0)});
    CHECK(isClosed(halves.below));
}
