#include "geometry/occt/connected_pieces.hpp"
#include "geometry/occt/grid_split.hpp"
#include "geometry/occt/sew_to_solid.hpp"
#include "geometry/occt/shape.hpp"

#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_OBB.hxx>
#include <GProp_GProps.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <filesystem>
#include <stdexcept>

using Catch::Matchers::WithinAbs;
using geometry::occt::connectedPieces;
using geometry::occt::gridPlanes;
using geometry::occt::sewToSolid;
using geometry::occt::Shape;
using geometry::occt::splitOnGrid;

namespace
{
    const std::filesystem::path kAssets = SPLINTER3D_TEST_ASSETS_DIR;

    double volumeOf(const TopoDS_Shape& shape)
    {
        GProp_GProps props;
        BRepGProp::VolumeProperties(shape, props);
        return props.Mass();
    }
} // namespace

TEST_CASE("connectedPieces: rejects a null shape", "[geometry][connected_pieces]")
{
    CHECK_THROWS_AS(connectedPieces(Shape{}), std::invalid_argument);
}

TEST_CASE("connectedPieces: rejects a shape with no solid", "[geometry][connected_pieces]")
{
    // A raw mesh face, never sewn: exactly the mistake connectedPieces()
    // guards against (see sewToSolid()).
    const auto mesh = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    CHECK_THROWS_AS(connectedPieces(mesh), std::invalid_argument);
}

TEST_CASE("connectedPieces: a single solid is one piece", "[geometry][connected_pieces]")
{
    const Shape box(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    const auto  pieces = connectedPieces(box);

    REQUIRE(pieces.size() == 1);
    CHECK_THAT(volumeOf(pieces[0].value()), WithinAbs(volumeOf(box.value()), 1e-9));
}

TEST_CASE("connectedPieces: separates a grid split of a solid box", "[geometry][connected_pieces]")
{
    const Shape  box(BRepPrimAPI_MakeBox(30, 10, 10).Shape());
    const double volumeBefore = volumeOf(box.value());

    Bnd_OBB obb;
    BRepBndLib::AddOBB(box.value(), obb, true, true);
    const auto planes = gridPlanes(obb, 10, 10, 10);
    REQUIRE(planes.size() == 2);
    const auto split = splitOnGrid(box, obb, planes);

    const auto pieces = connectedPieces(split);
    REQUIRE(pieces.size() == 3); // 3 cells of 10x10x10

    double totalVolume = 0.0;
    for (const Shape& piece : pieces)
    {
        // Each cell is its own small box: fits within the same 10mm budget used to cut it.
        Bnd_OBB pieceObb;
        BRepBndLib::AddOBB(piece.value(), pieceObb, true, true);
        CHECK(pieceObb.XHSize() * 2.0 <= 10.0 + 1e-6);
        CHECK(pieceObb.YHSize() * 2.0 <= 10.0 + 1e-6);
        CHECK(pieceObb.ZHSize() * 2.0 <= 10.0 + 1e-6);
        totalVolume += volumeOf(piece.value());
    }
    CHECK_THAT(totalVolume, WithinAbs(volumeBefore, 1e-6));
}

TEST_CASE("connectedPieces: the full chain on an imported STL mesh", "[geometry][connected_pieces]")
{
    // toBRep() -> sewToSolid() -> gridPlanes()/splitOnGrid() -> connectedPieces():
    // the whole pipeline the report's conclusion calls for, on real STL data.
    const auto   mesh         = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    const auto   solid        = sewToSolid(Shape::toBRep(mesh));
    const double volumeBefore = volumeOf(solid.value());

    Bnd_OBB obb;
    BRepBndLib::AddOBB(solid.value(), obb, true, true);
    const auto planes = gridPlanes(obb, 0.4, 0.4, 0.4); // 3 cells per axis
    REQUIRE(planes.size() == 6);
    const auto split = splitOnGrid(solid, obb, planes);

    const auto pieces = connectedPieces(split);
    REQUIRE(pieces.size() == 27); // 3x3x3 cells

    double totalVolume = 0.0;
    for (const Shape& piece : pieces)
        totalVolume += volumeOf(piece.value());
    CHECK_THAT(totalVolume, WithinAbs(volumeBefore, 1e-9));
}
