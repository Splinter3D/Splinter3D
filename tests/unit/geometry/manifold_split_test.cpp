#include "geometry/manifold/manifold_split.hpp"
#include "geometry/manifold/mesh_conversion.hpp"
#include "geometry/occt/grid_split.hpp"
#include "geometry/occt/shape.hpp"

#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <Bnd_OBB.hxx>
#include <GProp_GProps.hxx>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <chrono>
#include <filesystem>
#include <manifold/manifold.h>
#include <stdexcept>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using geometry::manifold::decompose;
using geometry::manifold::fromManifold;
using geometry::manifold::splitByPlane;
using geometry::manifold::toManifold;
using geometry::occt::GridPlane;
using geometry::occt::Shape;

namespace
{
    const std::filesystem::path kAssets = SPLINTER3D_TEST_ASSETS_DIR;

    double volumeOf(const TopoDS_Shape& shape)
    {
        GProp_GProps props;
        BRepGProp::VolumeProperties(shape, props);
        return props.Mass();
    }

    // Built directly out of Manifold's own primitives and booleans, not via
    // OCCT at all: a 300x100x100 "long arm" fused to a 100x100x200 "short
    // arm" stacked on one end, at the same 10x-realistic scale as
    // CUTTING_NOTES.txt's "checking at real scale" L-shape - where OCCT's
    // BRepAlgoAPI_Splitter-based pipeline hung for 90+ seconds. Also doubles
    // as a fromManifold() exercise, since that's how it gets wrapped as a Shape.
    Shape lShape()
    {
        const auto longArm  = ::manifold::Manifold::Cube(::manifold::vec3(300, 100, 100));
        const auto shortArm = ::manifold::Manifold::Cube(::manifold::vec3(100, 100, 200))
                                  .Translate(::manifold::vec3(0, 0, 100));
        return fromManifold(longArm + shortArm);
    }
} // namespace

TEST_CASE("toManifold: rejects a shape that is not a mesh", "[geometry][manifold_split]")
{
    const auto brep = Shape::toBRep(Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl"));
    CHECK_THROWS_AS(toManifold(brep), std::invalid_argument);
}

TEST_CASE("toManifold/fromManifold: round-trips an imported STL mesh", "[geometry][manifold_split]")
{
    const auto   mesh         = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    const double volumeBefore = volumeOf(mesh.value());

    const auto manifoldMesh = toManifold(mesh);
    CHECK(manifoldMesh.Status() == ::manifold::Manifold::Error::NoError);
    CHECK_THAT(manifoldMesh.Volume(), WithinRel(volumeBefore, 1e-6));

    const auto roundTripped = fromManifold(manifoldMesh);
    CHECK(roundTripped.triangleCount() == mesh.triangleCount());
    CHECK_THAT(volumeOf(roundTripped.value()), WithinRel(volumeBefore, 1e-6));
}

TEST_CASE("splitByPlane: rejects a shape that is not a mesh", "[geometry][manifold_split]")
{
    const auto brep = Shape::toBRep(Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl"));
    CHECK_THROWS_AS(splitByPlane(brep, gp_Dir(1, 0, 0), 0.0), std::invalid_argument);
}

TEST_CASE("splitByPlane: cuts a cube in half, volume conserved", "[geometry][manifold_split]")
{
    const Shape  cube         = fromManifold(::manifold::Manifold::Cube(::manifold::vec3(10, 10, 10), /*center=*/true));
    const double volumeBefore = volumeOf(cube.value());

    const auto [first, second] = splitByPlane(cube, gp_Dir(1, 0, 0), 0.0);

    const double firstVolume  = volumeOf(first.value());
    const double secondVolume = volumeOf(second.value());
    CHECK_THAT(firstVolume, WithinRel(500.0, 1e-6));
    CHECK_THAT(secondVolume, WithinRel(500.0, 1e-6));
    CHECK_THAT(firstVolume + secondVolume, WithinRel(volumeBefore, 1e-6));
}

TEST_CASE("splitByPlane: finishes in well under a second at a realistic part scale",
          "[geometry][manifold_split]")
{
    // The exact scenario CUTTING_NOTES.txt's "checking at real scale" section
    // describes as hanging for 90+ seconds through BRepAlgoAPI_Splitter - the
    // whole reason this module exists. A single cut here is one of the ~177
    // candidates a real search would try per piece at this scale and step.
    const Shape  shape        = lShape();
    const double volumeBefore = volumeOf(shape.value());

    const auto start           = std::chrono::steady_clock::now();
    const auto [first, second] = splitByPlane(shape, gp_Dir(1, 0, 0), 150.0);
    const auto elapsed         = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    CHECK(elapsed < 1.0);
    CHECK_THAT(volumeOf(first.value()) + volumeOf(second.value()), WithinRel(volumeBefore, 1e-6));
}

TEST_CASE("splitByPlane: the GridPlane overload matches the world-normal one",
          "[geometry][manifold_split]")
{
    const Shape cube = fromManifold(::manifold::Manifold::Cube(::manifold::vec3(10, 10, 10), /*center=*/true));

    Bnd_OBB obb;
    BRepBndLib::AddOBB(cube.value(), obb, true, true);

    // offset=0 along whichever OBB axis is X, through the world-space origin
    // the cube is centered on: both overloads should agree exactly.
    const auto [gridFirst, gridSecond]     = splitByPlane(cube, obb, GridPlane{GridPlane::Axis::X, 0.0});
    const auto [normalFirst, normalSecond] = splitByPlane(cube, gp_Dir(obb.XDirection()), 0.0);

    CHECK_THAT(volumeOf(gridFirst.value()), WithinRel(volumeOf(normalFirst.value()), 1e-6));
    CHECK_THAT(volumeOf(gridSecond.value()), WithinRel(volumeOf(normalSecond.value()), 1e-6));
}

TEST_CASE("decompose: a single connected shape is one piece", "[geometry][manifold_split]")
{
    const Shape cube = fromManifold(::manifold::Manifold::Cube(::manifold::vec3(10, 10, 10)));

    const auto pieces = decompose(cube);

    REQUIRE(pieces.size() == 1);
    CHECK_THAT(volumeOf(pieces[0].value()), WithinRel(volumeOf(cube.value()), 1e-6));
}

TEST_CASE("decompose: separates two genuinely disjoint pieces", "[geometry][manifold_split]")
{
    // Two cubes nowhere near each other, held in a single Manifold the same
    // way splitByPlane()'s own two halves would be if either one of them is
    // itself split across a non-convex shape - needs connectivity
    // separation after the fact, same role connectedPieces() plays for the
    // OCCT path (see its own CUTTING_NOTES.txt entry on why that is not a
    // trivial problem to get right).
    const auto  cubeA    = ::manifold::Manifold::Cube(::manifold::vec3(10, 10, 10));
    const auto  cubeB    = ::manifold::Manifold::Cube(::manifold::vec3(10, 10, 10)).Translate(::manifold::vec3(100, 0, 0));
    const Shape combined = fromManifold(cubeA + cubeB);

    const auto pieces = decompose(combined);

    REQUIRE(pieces.size() == 2);
    double totalVolume = 0.0;
    for (const Shape& piece : pieces)
        totalVolume += volumeOf(piece.value());
    CHECK_THAT(totalVolume, WithinRel(volumeOf(combined.value()), 1e-6));
}

TEST_CASE("decompose: rejects a shape that is not a mesh", "[geometry][manifold_split]")
{
    const auto brep = Shape::toBRep(Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl"));
    CHECK_THROWS_AS(decompose(brep), std::invalid_argument);
}
