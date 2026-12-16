#include "geometry/manifold/manifold_split.hpp"
#include "geometry/manifold/mesh_conversion.hpp"
#include "geometry/occt/bsp_split.hpp"
#include "geometry/occt/build_volume_fit.hpp"
#include "geometry/occt/shape.hpp"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <filesystem>
#include <manifold/manifold.h>
#include <stdexcept>

using Catch::Matchers::WithinAbs;
using geometry::manifold::fromManifold;
using geometry::manifold::meshBoundingBox;
using geometry::occt::fitsBuildVolume;
using geometry::occt::greedyBspSplit;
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

    // meshBoundingBox(), not BRepBndLib::AddOBB(): the latter silently
    // mismeasures a bare mesh shape (no real OCCT topology) - see
    // manifold_split.hpp's own header comment and CUTTING_NOTES.txt.
    bool fits(const Shape& shape, double maxX, double maxY, double maxZ)
    {
        return fitsBuildVolume(meshBoundingBox(shape), maxX, maxY, maxZ);
    }

    // The mesh-shape equivalent of BRepPrimAPI_MakeBox(dx, dy, dz): a box
    // spanning [0, dx] x [0, dy] x [0, dz], built via Manifold directly
    // instead of OCCT (greedyBspSplit() now cuts through Manifold - see
    // bsp_split.hpp - so its input is a mesh shape, not an OCCT solid).
    Shape box(double dx, double dy, double dz)
    {
        return fromManifold(::manifold::Manifold::Cube(::manifold::vec3(dx, dy, dz)));
    }
} // namespace

TEST_CASE("greedyBspSplit: rejects a null shape", "[geometry][bsp_split]")
{
    CHECK_THROWS_AS(greedyBspSplit(Shape{}, 10, 10, 10), std::invalid_argument);
}

TEST_CASE("greedyBspSplit: rejects a shape that is not a mesh", "[geometry][bsp_split]")
{
    const auto brep = Shape::toBRep(Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl"));
    CHECK_THROWS_AS(greedyBspSplit(brep, 10, 10, 10), std::invalid_argument);
}

TEST_CASE("greedyBspSplit: rejects a non-positive maximum dimension", "[geometry][bsp_split]")
{
    CHECK_THROWS_AS(greedyBspSplit(box(10, 10, 10), 0.0, 10, 10), std::invalid_argument);
}

TEST_CASE("greedyBspSplit: a piece that already fits is returned as is, uncut", "[geometry][bsp_split]")
{
    const Shape small  = box(8, 8, 8);
    const auto  pieces = greedyBspSplit(small, 10, 10, 10);

    REQUIRE(pieces.size() == 1);
    CHECK(pieces[0].value().IsSame(small.value()));
}

TEST_CASE("greedyBspSplit: halves a long box until every piece fits", "[geometry][bsp_split]")
{
    // 30x10x10 does not fit a 10x10x10 volume. Halving the longest axis each
    // time: 30 -> two 15s (still too long) -> four 7.5s (now they fit).
    // A direct grid split could do this in 3 equal cells; the greedy
    // baseline settles for a power of two instead (see bsp_split.hpp).
    const Shape  longBox      = box(30, 10, 10);
    const double volumeBefore = volumeOf(longBox.value());

    const auto pieces = greedyBspSplit(longBox, 10, 10, 10);

    REQUIRE(pieces.size() == 4);
    double totalVolume = 0.0;
    for (const Shape& piece : pieces)
    {
        CHECK(fits(piece, 10, 10, 10));
        totalVolume += volumeOf(piece.value());
    }
    CHECK_THAT(totalVolume, WithinAbs(volumeBefore, 1e-6));
}

TEST_CASE("greedyBspSplit: gives up past maxDepth instead of looping forever", "[geometry][bsp_split]")
{
    CHECK_THROWS_AS(greedyBspSplit(box(30, 10, 10), 10, 10, 10, /*maxDepth=*/0), std::runtime_error);
}

TEST_CASE("greedyBspSplit: the full chain on an imported STL mesh", "[geometry][bsp_split]")
{
    // fromSTL() -> greedyBspSplit() directly: no toBRep()/sewToSolid() needed
    // any more now that cutting goes through Manifold instead of OCCT's own
    // booleans - the whole point of this rewiring (see bsp_split.hpp).
    const auto   mesh         = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    const double volumeBefore = volumeOf(mesh.value());

    const auto pieces = greedyBspSplit(mesh, 0.4, 0.4, 0.4);

    REQUIRE_FALSE(pieces.empty());
    double totalVolume = 0.0;
    for (const Shape& piece : pieces)
    {
        CHECK(fits(piece, 0.4, 0.4, 0.4));
        totalVolume += volumeOf(piece.value());
    }
    CHECK_THAT(totalVolume, WithinAbs(volumeBefore, 1e-9));
}
