#include "geometry/occt/bsp_split.hpp"
#include "geometry/occt/build_volume_fit.hpp"
#include "geometry/occt/sew_to_solid.hpp"
#include "geometry/occt/shape.hpp"

#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_OBB.hxx>
#include <GProp_GProps.hxx>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <filesystem>
#include <stdexcept>

using Catch::Matchers::WithinAbs;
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

    bool fits(const Shape& shape, double maxX, double maxY, double maxZ)
    {
        Bnd_OBB obb;
        BRepBndLib::AddOBB(shape.value(), obb, true, true);
        return fitsBuildVolume(obb, maxX, maxY, maxZ);
    }
} // namespace

TEST_CASE("greedyBspSplit: rejects a shape with no solid", "[geometry][bsp_split]")
{
    CHECK_THROWS_AS(greedyBspSplit(Shape{}, 10, 10, 10), std::invalid_argument);
}

TEST_CASE("greedyBspSplit: rejects a non-positive maximum dimension", "[geometry][bsp_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    CHECK_THROWS_AS(greedyBspSplit(box, 0.0, 10, 10), std::invalid_argument);
}

TEST_CASE("greedyBspSplit: a piece that already fits is returned as is, uncut", "[geometry][bsp_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(8, 8, 8).Shape());
    const auto  pieces = greedyBspSplit(box, 10, 10, 10);

    REQUIRE(pieces.size() == 1);
    CHECK(pieces[0].value().IsSame(box.value()));
}

TEST_CASE("greedyBspSplit: halves a long box until every piece fits", "[geometry][bsp_split]")
{
    // 30x10x10 does not fit a 10x10x10 volume. Halving the longest axis each
    // time: 30 -> two 15s (still too long) -> four 7.5s (now they fit).
    // A direct grid split could do this in 3 equal cells; the greedy
    // baseline settles for a power of two instead (see bsp_split.hpp).
    const Shape  box(BRepPrimAPI_MakeBox(30, 10, 10).Shape());
    const double volumeBefore = volumeOf(box.value());

    const auto pieces = greedyBspSplit(box, 10, 10, 10);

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
    const Shape box(BRepPrimAPI_MakeBox(30, 10, 10).Shape());
    CHECK_THROWS_AS(greedyBspSplit(box, 10, 10, 10, /*maxDepth=*/0), std::runtime_error);
}

TEST_CASE("greedyBspSplit: the full chain on an imported STL mesh", "[geometry][bsp_split]")
{
    // fromSTL() -> toBRep() -> sewToSolid() -> greedyBspSplit(): the report's
    // conclusion sequence, one step further than connected_pieces_test.cpp.
    const auto   mesh         = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    const auto   solid        = geometry::occt::sewToSolid(Shape::toBRep(mesh));
    const double volumeBefore = volumeOf(solid.value());

    const auto pieces = greedyBspSplit(solid, 0.4, 0.4, 0.4);

    REQUIRE_FALSE(pieces.empty());
    double totalVolume = 0.0;
    for (const Shape& piece : pieces)
    {
        CHECK(fits(piece, 0.4, 0.4, 0.4));
        totalVolume += volumeOf(piece.value());
    }
    CHECK_THAT(totalVolume, WithinAbs(volumeBefore, 1e-9));
}
