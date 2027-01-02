#include "geometry/occt/shape.hpp"
#include "geometry/occt/transform.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/placement.hpp"
#include "geometry/section/stretch.hpp"
#include "support/meshes.hpp"

#include <BRepPrimAPI_MakeBox.hxx>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>

using Catch::Approx;
using geometry::occt::Shape;
using geometry::occt::Transform;
using geometry::section::Box3;
using geometry::section::boxAround;
using geometry::section::fromTransform;
using geometry::section::Linear;
using geometry::section::scaling;
using geometry::section::stretched;
using geometry::section::toShape;
using geometry::section::Vec3;
using tests::support::makeBox;
using tests::support::makeSphere;

namespace
{
    void checkPoint(const Vec3& point, const Vec3& expected)
    {
        CHECK(point.x == Approx(expected.x).margin(1e-5));
        CHECK(point.y == Approx(expected.y).margin(1e-5));
        CHECK(point.z == Approx(expected.z).margin(1e-5));
    }
} // namespace

TEST_CASE("Linear: one after the other, and back", "[geometry][stretch]")
{
    const Linear a{{Vec3{1, 2, 0}, Vec3{0, 3, 1}, Vec3{1, 0, 2}}};
    const Linear b = scaling({2, 3, 4});
    const Vec3   p{1, -2, 3};
    checkPoint(b.after(a) * p, b * (a * p));
    checkPoint(a.inverse() * (a * p), p);
    CHECK(a.volume() == Approx(8.0));
    CHECK(b.volume() == Approx(24.0));
    CHECK(Linear{}.volume() == Approx(1.0));
}

TEST_CASE("scaling: along the scene's axes, whatever way the shape is turned", "[geometry][stretch]")
{
    // Turned by 90 degrees around Z, what shows along X is the shape's own Y.
    const auto rotation = fromTransform(Transform{.rotateZ = 90}).rotation;
    checkPoint(scaling({2, 1, 1}, rotation) * Vec3{1, 1, 1}, {1, 2, 1});
    // The same in every direction, it is exactly that.
    CHECK(scaling({1.5, 1.5, 1.5}, rotation) == scaling({1.5, 1.5, 1.5}));
}

TEST_CASE("stretched: a mesh keeps its triangles, a B-Rep its shape", "[geometry][stretch]")
{
    const auto shape  = toShape(makeBox({0, 0, 0}, {10, 20, 30}), Shape::Precision::Double);
    const auto larger = stretched(shape, scaling({2, 1, 0.5}));
    CHECK(larger.triangleCount() == 12);
    CHECK(larger.precision() == Shape::Precision::Double);
    const Box3 box = boxAround(larger, {});
    checkPoint(box.min, {0, 0, 0});
    checkPoint(box.max, {20, 20, 15});
    checkPoint(boxAround(shape, {}).max, {10, 20, 30}); // as it was

    const Shape solid(BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape());
    checkPoint(boxAround(stretched(solid, scaling({2, 1, 0.5})), {}).max, {20, 20, 15});
}

TEST_CASE("boxAround: touches the shape, even turned", "[geometry][stretch]")
{
    const auto sphere = toShape(makeSphere({0, 0, 0}, 10.0));
    const auto box    = boxAround(sphere, fromTransform(Transform{.moveX = 100, .rotateX = 45, .rotateY = 45}));
    CHECK(box.size().x == Approx(20.0).margin(0.1)); // the box around its box would be 34 wide
    CHECK(box.center().x == Approx(100.0).margin(0.1));
    CHECK(boxAround(Shape{}, {}).empty());
}
