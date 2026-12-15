#include "geometry/occt/grid_split.hpp"
#include "geometry/occt/shape.hpp"
#include "support/progress_probe.hpp"

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_OBB.hxx>
#include <GProp_GProps.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <filesystem>
#include <gp.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <numbers>
#include <stdexcept>

using Catch::Matchers::WithinAbs;
using geometry::occt::GridPlane;
using geometry::occt::gridPlanes;
using geometry::occt::Shape;
using geometry::occt::splitOnGrid;

namespace
{
    const std::filesystem::path kAssets = SPLINTER3D_TEST_ASSETS_DIR;

    // World-axis-aligned OBB, as BRepBndLib::AddOBB would build for a
    // non-rotated shape: easiest to reason about for gridPlanes() alone.
    Bnd_OBB axisAlignedBox(double hx, double hy, double hz)
    {
        return Bnd_OBB(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0), gp_Dir(0, 1, 0), gp_Dir(0, 0, 1), hx, hy, hz);
    }

    int countShapes(const TopoDS_Shape& shape, TopAbs_ShapeEnum type)
    {
        int count = 0;
        for (TopExp_Explorer it(shape, type); it.More(); it.Next())
            ++count;
        return count;
    }

    double volumeOf(const TopoDS_Shape& shape)
    {
        GProp_GProps props;
        BRepGProp::VolumeProperties(shape, props);
        return props.Mass();
    }
} // namespace

TEST_CASE("gridPlanes: a box that already fits needs no cut", "[geometry][grid_split]")
{
    const auto box = axisAlignedBox(4, 4, 4);
    CHECK(gridPlanes(box, 10, 10, 10).empty());
}

TEST_CASE("gridPlanes: cuts evenly along the one axis that overflows", "[geometry][grid_split]")
{
    const auto box    = axisAlignedBox(15, 4, 4); // 30mm full size on X
    const auto planes = gridPlanes(box, 10, 10, 10);

    REQUIRE(planes.size() == 2); // 30mm / 10mm -> 3 cells -> 2 interior cuts
    for (const GridPlane& plane : planes)
        CHECK(plane.axis == GridPlane::Axis::X);

    std::vector<double> offsets;
    for (const GridPlane& plane : planes)
        offsets.push_back(plane.offset);
    std::sort(offsets.begin(), offsets.end());
    CHECK_THAT(offsets[0], WithinAbs(-5.0, 1e-9));
    CHECK_THAT(offsets[1], WithinAbs(5.0, 1e-9));
}

TEST_CASE("gridPlanes: cuts every oversized axis independently", "[geometry][grid_split]")
{
    const auto box    = axisAlignedBox(15, 15, 15); // 30mm on every axis
    const auto planes = gridPlanes(box, 10, 10, 10);

    REQUIRE(planes.size() == 6); // 2 cuts per axis
    CHECK(std::count_if(planes.begin(), planes.end(),
                        [](const GridPlane& p) { return p.axis == GridPlane::Axis::X; }) == 2);
    CHECK(std::count_if(planes.begin(), planes.end(),
                        [](const GridPlane& p) { return p.axis == GridPlane::Axis::Y; }) == 2);
    CHECK(std::count_if(planes.begin(), planes.end(),
                        [](const GridPlane& p) { return p.axis == GridPlane::Axis::Z; }) == 2);
}

TEST_CASE("gridPlanes: an exact multiple still cuts into equal cells", "[geometry][grid_split]")
{
    const auto box    = axisAlignedBox(10, 4, 4); // exactly 20mm on X
    const auto planes = gridPlanes(box, 10, 10, 10);

    REQUIRE(planes.size() == 1); // 20mm / 10mm -> 2 cells -> 1 interior cut
    CHECK_THAT(planes[0].offset, WithinAbs(0.0, 1e-9));
}

TEST_CASE("gridPlanes: rejects a non-positive maximum dimension", "[geometry][grid_split]")
{
    const auto box = axisAlignedBox(4, 4, 4);
    CHECK_THROWS_AS(gridPlanes(box, 0.0, 10, 10), std::invalid_argument);
    CHECK_THROWS_AS(gridPlanes(box, 10, -1.0, 10), std::invalid_argument);
}

TEST_CASE("splitOnGrid: a no-op with no planes returns the shape as is", "[geometry][grid_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    const auto  result = splitOnGrid(box, Bnd_OBB(), {});
    CHECK(result.value().IsSame(box.value()));
}

TEST_CASE("splitOnGrid: rejects a null shape", "[geometry][grid_split]")
{
    CHECK_THROWS_AS(splitOnGrid(Shape{}, Bnd_OBB(), {GridPlane{GridPlane::Axis::X, 0.0}}), std::invalid_argument);
}

TEST_CASE("splitOnGrid: rejects a mesh shape (toBRep() first)", "[geometry][grid_split]")
{
    const auto mesh = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    CHECK_THROWS_AS(splitOnGrid(mesh, Bnd_OBB(), {GridPlane{GridPlane::Axis::X, 0.0}}), std::invalid_argument);
}

TEST_CASE("splitOnGrid: cuts a solid box that overflows, volume unchanged", "[geometry][grid_split]")
{
    const Shape  box(BRepPrimAPI_MakeBox(30, 10, 10).Shape());
    const int    facesBefore  = countShapes(box.value(), TopAbs_FACE);
    const double volumeBefore = volumeOf(box.value());

    Bnd_OBB obb;
    BRepBndLib::AddOBB(box.value(), obb, true, true);
    const auto planes = gridPlanes(obb, 10, 10, 10);
    REQUIRE(planes.size() == 2);

    const auto result = splitOnGrid(box, obb, planes);

    CHECK_FALSE(result.isNull());
    CHECK(countShapes(result.value(), TopAbs_FACE) > facesBefore);
    CHECK_THAT(volumeOf(result.value()), WithinAbs(volumeBefore, 1e-6));

    // The envelope itself must stay the same size: a grid split rearranges
    // faces, it never trims or grows the overall shape.
    Bnd_OBB resultObb;
    BRepBndLib::AddOBB(result.value(), resultObb, true, true);
    CHECK_THAT(resultObb.XHSize(), WithinAbs(obb.XHSize(), 1e-6));
    CHECK_THAT(resultObb.YHSize(), WithinAbs(obb.YHSize(), 1e-6));
    CHECK_THAT(resultObb.ZHSize(), WithinAbs(obb.ZHSize(), 1e-6));
}

TEST_CASE("splitOnGrid: follows the OBB's own axes on a rotated shape", "[geometry][grid_split]")
{
    gp_Trsf rotation;
    rotation.SetRotation(gp_Ax1(gp::Origin(), gp::DZ()), std::numbers::pi / 180.0 * 37.0);

    const Shape  box(BRepBuilderAPI_Transform(BRepPrimAPI_MakeBox(30, 10, 10).Shape(), rotation).Shape());
    const double volumeBefore = volumeOf(box.value());

    Bnd_OBB obb;
    BRepBndLib::AddOBB(box.value(), obb, true, true);
    // A tight OBB on a 30x10x10 box, however it is rotated in world space, still
    // measures {15, 5, 5} as its own half-sizes - AddOBB is free to label its three
    // local axes X/Y/Z in any order, so compare the sorted set, not one axis by name.
    std::vector<double> halfSizes{obb.XHSize(), obb.YHSize(), obb.ZHSize()};
    std::sort(halfSizes.begin(), halfSizes.end());
    CHECK_THAT(halfSizes[0], WithinAbs(5.0, 1e-6));
    CHECK_THAT(halfSizes[1], WithinAbs(5.0, 1e-6));
    CHECK_THAT(halfSizes[2], WithinAbs(15.0, 1e-6));

    const auto planes = gridPlanes(obb, 10, 10, 10);
    REQUIRE(planes.size() == 2);

    const auto result = splitOnGrid(box, obb, planes);
    CHECK_THAT(volumeOf(result.value()), WithinAbs(volumeBefore, 1e-6));
}

TEST_CASE("splitOnGrid: reports progress and stops when cancelled", "[geometry][grid_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(30, 10, 10).Shape());
    Bnd_OBB     obb;
    BRepBndLib::AddOBB(box.value(), obb, true, true);
    const auto planes = gridPlanes(obb, 10, 10, 10);

    occ::handle<tests::support::ProgressProbe> probe = new tests::support::ProgressProbe();
    (void) splitOnGrid(box, obb, planes, probe->Start());
    CHECK(probe->maxPosition >= 0.99);

    occ::handle<tests::support::ProgressProbe> cancelledProbe = new tests::support::ProgressProbe();
    cancelledProbe->cancel                                    = true;
    CHECK_THROWS_AS(splitOnGrid(box, obb, planes, cancelledProbe->Start()), std::runtime_error);
}

TEST_CASE("gridPlanes + splitOnGrid: the full chain on an imported STL mesh", "[geometry][grid_split]")
{
    // 1x1x1 cube fixture, converted to B-Rep as the report's conclusion requires
    // before any boolean (see geometry/README.md: Shape::toBRep()).
    const auto   mesh         = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    const auto   brep         = Shape::toBRep(mesh);
    const double volumeBefore = volumeOf(brep.value());

    Bnd_OBB obb;
    BRepBndLib::AddOBB(brep.value(), obb, true, true);
    const auto planes = gridPlanes(obb, 0.4, 0.4, 0.4); // forces 3 cells per axis

    REQUIRE(planes.size() == 6);
    const auto result = splitOnGrid(brep, obb, planes);

    CHECK_FALSE(result.isNull());
    CHECK_THAT(volumeOf(result.value()), WithinAbs(volumeBefore, 1e-9));
}
