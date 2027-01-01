#include "geometry/occt/mesh_pick_index.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/paint/stroke.hpp"
#include "geometry/paint/surface.hpp"
#include "geometry/section/mesh.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <memory>
#include <numbers>
#include <set>
#include <vector>

using Catch::Approx;
using geometry::occt::MeshPickIndex;
using geometry::occt::Shape;
using geometry::paint::kNowhere;
using geometry::paint::nearestTriangles;
using geometry::paint::Spot;
using geometry::paint::Stroke;
using geometry::paint::surfaceAround;
using geometry::section::fromShape;
using geometry::section::isClosed;
using geometry::section::Mesh;
using geometry::section::toShape;
using geometry::section::Vec3;
using geometry::section::volumeOf;
using tests::support::makeBox;
using tests::support::makeSphere;

namespace
{
    double areaOf(const Stroke::Corners& corners)
    {
        return length(cross(corners[1] - corners[0], corners[2] - corners[0])) / 2.0;
    }

    double areaOf(const Mesh& mesh, const std::vector<std::uint32_t>& triangles)
    {
        double area = 0.0;
        for (const auto triangle : triangles)
            area += areaOf(mesh.corners(mesh.triangles[triangle]));
        return area;
    }

    constexpr Vec3 kUp{0, 0, 1};
} // namespace

TEST_CASE("Stroke: a dab on a large flat face is round, and the mesh stays closed", "[geometry][paint]")
{
    for (const auto precision : {Shape::Precision::Single, Shape::Precision::Double})
    {
        const auto shape = toShape(makeBox({0, 0, 0}, {100, 100, 20}), precision);
        Stroke     stroke(shape, MeshPickIndex::build(shape), 10.0);
        double     drawn = 0.0;
        for (const auto& corners : stroke.dab({30, 40, 20}, kUp))
        {
            drawn += areaOf(corners);
            for (const auto& corner : corners)
                CHECK(corner.z == Approx(20.0));
        }
        CHECK(drawn == Approx(std::numbers::pi * 100.0).epsilon(0.04));

        const auto result = stroke.take();
        const auto mesh   = fromShape(result.shape);
        CHECK(mesh.triangles.size() == 12 + result.added.size());
        CHECK(result.added.size() < 2000);
        CHECK(isClosed(mesh));
        CHECK(volumeOf(mesh) == Approx(200'000.0));
        CHECK(areaOf(mesh, result.covered) == Approx(drawn));
        CHECK(result.shape.precision() == precision);
        CHECK(stroke.isOf(shape));
        CHECK_FALSE(stroke.isOf(result.shape));
    }
}

TEST_CASE("Stroke: dabs add up, over edges, and only on the side seen", "[geometry][paint]")
{
    const auto shape = toShape(makeBox({0, 0, 0}, {100, 100, 2}));
    Stroke     stroke(shape, MeshPickIndex::build(shape), 5.0);
    double     drawn = 0.0;
    for (int x = 20; x <= 80; ++x)
        for (const auto& corners : stroke.dab({static_cast<double>(x), 50, 2}, kUp))
        {
            drawn += areaOf(corners);
            CHECK(std::ranges::all_of(corners, [](const Vec3& corner) { return corner.z > 1.9; })); // not through the 2 mm
        }
    CHECK(drawn == Approx(60.0 * 10.0 + std::numbers::pi * 25.0).epsilon(0.05));
    CHECK(stroke.dab({50, 50, 2}, kUp).empty()); // all there already

    // Over the edge of the box: both faces seen are covered.
    const auto corner = stroke.dab({100, 50, 2}, {1, 0, 1});
    CHECK(std::ranges::any_of(corner, [](const auto& each) { return std::ranges::all_of(each, [](const Vec3& p) { return p.x == 100.0; }); }));

    const auto result = stroke.take();
    CHECK(isClosed(fromShape(result.shape)));
    // Each piece says what it is a piece of, and none is covered twice.
    CHECK(std::ranges::all_of(result.added, [](std::uint32_t source) { return source < 12; }));
    CHECK(std::set<std::uint32_t>(result.covered.begin(), result.covered.end()).size() == result.covered.size());
}

TEST_CASE("Stroke: a fine mesh is painted as it is", "[geometry][paint]")
{
    const auto shape = toShape(makeSphere({0, 0, 0}, 20.0, 6));
    Stroke     stroke(shape, MeshPickIndex::build(shape), 8.0);
    CHECK_FALSE(stroke.dab({0, 0, 20}, kUp).empty());
    const auto result = stroke.take();
    CHECK(result.added.empty());
    CHECK(result.shape.value().IsSame(shape.value()));
    CHECK(areaOf(fromShape(shape), result.covered) == Approx(std::numbers::pi * 64.0).epsilon(0.05));
}

TEST_CASE("surfaceAround: up to the edges", "[geometry][paint]")
{
    const auto box = toShape(makeBox({0, 0, 0}, {10, 10, 10}));
    for (std::uint32_t triangle = 0; triangle < 12; ++triangle)
    {
        auto face = surfaceAround(box, triangle);
        std::ranges::sort(face);
        CHECK(face == std::vector<std::uint32_t>{triangle / 2 * 2, triangle / 2 * 2 + 1});
    }
    CHECK(surfaceAround(box, 0, 91.0).size() == 12);

    const auto sphere = toShape(makeSphere({0, 0, 0}, 20.0, 4));
    CHECK(std::cmp_equal(surfaceAround(sphere, 5).size(), sphere.triangleCount())); // no edge on it
}

TEST_CASE("nearestTriangles: each piece finds what it was cut from", "[geometry][paint]")
{
    const auto mesh  = makeBox({0, 0, 0}, {10, 10, 1});
    const auto index = MeshPickIndex::build(toShape(mesh));
    const auto spot  = [&](std::size_t i) {
        const auto [a, b, c] = mesh.corners(mesh.triangles[i % 12]);
        return i < 12 ? Spot{(a + b + c) * (1.0 / 3.0), cross(b - a, c - a)} : Spot{}; // those of a joint are of nothing
    };
    const auto nearest = nearestTriangles(*index, 14, spot, 0.01);
    for (std::uint32_t i = 0; i < 12; ++i)
        CHECK(nearest[i] == i);
    CHECK(nearest[12] == kNowhere);

    CHECK(nearestTriangles(*index, 1, [](std::size_t) { return Spot{{5, 5, 3}, kUp}; }, 0.5).front() == kNowhere); // too far
    CHECK(index->closest({5, 5, 3}, {0, 0, -1}, 5.0).has_value());                                                 // the face below
    CHECK(index->closest({5, 5, 1.2}, {}, 0.5).has_value());
}
