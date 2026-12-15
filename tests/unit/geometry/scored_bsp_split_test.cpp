#include "geometry/occt/bsp_split.hpp"
#include "geometry/occt/scored_bsp_split.hpp"
#include "geometry/occt/sew_to_solid.hpp"
#include "geometry/occt/shape.hpp"

#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_OBB.hxx>
#include <GProp_GProps.hxx>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <filesystem>
#include <gp_Pnt.hxx>
#include <stdexcept>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using geometry::occt::greedyBspSplit;
using geometry::occt::scoredBspSplit;
using geometry::occt::sewToSolid;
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

    double obbVolumeOf(const TopoDS_Shape& shape)
    {
        Bnd_OBB obb;
        BRepBndLib::AddOBB(shape, obb, true, true);
        return 8.0 * obb.XHSize() * obb.YHSize() * obb.ZHSize();
    }

    double overallUtilization(const std::vector<Shape>& pieces)
    {
        double totalVolume    = 0.0;
        double totalObbVolume = 0.0;
        for (const Shape& piece : pieces)
        {
            totalVolume += volumeOf(piece.value());
            totalObbVolume += obbVolumeOf(piece.value());
        }
        return totalVolume / totalObbVolume;
    }

    // An L-shaped solid: a 30x10x10 "long arm" with a 10x10x20 "short arm"
    // stacked on one end, going further up in Z. Its own bounding box
    // (30x10x30) has a big empty corner the long arm doesn't reach into -
    // exactly the kind of shape where WHERE you cut starts to matter, unlike
    // a plain box (any cut through a box is equally efficient).
    Shape lShape()
    {
        const TopoDS_Shape longArm  = BRepPrimAPI_MakeBox(30, 10, 10).Shape();
        const TopoDS_Shape shortArm = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 10), 10, 10, 20).Shape();
        return Shape(BRepAlgoAPI_Fuse(longArm, shortArm).Shape());
    }
} // namespace

TEST_CASE("scoredBspSplit: rejects a shape with no solid", "[geometry][scored_bsp_split]")
{
    CHECK_THROWS_AS(scoredBspSplit(Shape{}, 10, 10, 10, 5), std::invalid_argument);
}

TEST_CASE("scoredBspSplit: rejects a non-positive maximum dimension", "[geometry][scored_bsp_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    CHECK_THROWS_AS(scoredBspSplit(box, 0.0, 10, 10, 5), std::invalid_argument);
}

TEST_CASE("scoredBspSplit: a piece that already fits is returned as is, uncut", "[geometry][scored_bsp_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(8, 8, 8).Shape());
    const auto  pieces = scoredBspSplit(box, 10, 10, 10, 5);

    REQUIRE(pieces.size() == 1);
    CHECK(pieces[0].value().IsSame(box.value()));
}

TEST_CASE("scoredBspSplit: gives up past maxDepth instead of looping forever", "[geometry][scored_bsp_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(30, 10, 10).Shape());
    CHECK_THROWS_AS(scoredBspSplit(box, 10, 10, 10, 5, /*maxDepth=*/0), std::runtime_error);
}

TEST_CASE("scoredBspSplit: a step too coarse for the piece fails loudly", "[geometry][scored_bsp_split]")
{
    // Half-size 5 (full 10mm) along every axis once oversized relative to a
    // smaller build volume: no interior candidate exists with a 20mm step.
    const Shape box(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    CHECK_THROWS_AS(scoredBspSplit(box, 4, 4, 4, /*step=*/20), std::runtime_error);
}

TEST_CASE("scoredBspSplit: picks better cuts than greedyBspSplit's blind bisection", "[geometry][scored_bsp_split]")
{
    const Shape  shape        = sewToSolid(lShape());
    const double volumeBefore = volumeOf(shape.value());

    const auto greedyPieces = greedyBspSplit(shape, 20, 20, 20);
    const auto scoredPieces = scoredBspSplit(shape, 20, 20, 20, /*step=*/5);

    double greedyVolume = 0.0;
    for (const Shape& piece : greedyPieces)
        greedyVolume += volumeOf(piece.value());
    double scoredVolume = 0.0;
    for (const Shape& piece : scoredPieces)
        scoredVolume += volumeOf(piece.value());
    CHECK_THAT(greedyVolume, WithinRel(volumeBefore, 1e-9));
    CHECK_THAT(scoredVolume, WithinRel(volumeBefore, 1e-9));

    const double greedyUtilization = overallUtilization(greedyPieces);
    const double scoredUtilization = overallUtilization(scoredPieces);
    // Measured on this fixture: greedy ~0.952 in 3 pieces, scored a perfect
    // 1.0 in 7. Scored genuinely finds a better-packed cut than blind
    // bisection (the assertion below), but "better packed" and "fewer
    // pieces" are different things a one-term scorer can trade against each
    // other - exactly why the report's own objective function weights piece
    // count far more heavily (alpha=1) than volume utilization (alpha=0.05).
    // This only asserts the one term scoredBspSplit actually optimizes for.
    INFO("greedy: utilization=" << greedyUtilization << ", " << greedyPieces.size() << " piece(s)");
    INFO("scored: utilization=" << scoredUtilization << ", " << scoredPieces.size() << " piece(s)");
    CHECK(scoredUtilization >= greedyUtilization);
    CHECK(scoredUtilization > 0.99); // effectively a perfect packing here
}

TEST_CASE("scoredBspSplit: the full chain on an imported STL mesh", "[geometry][scored_bsp_split]")
{
    const auto   mesh         = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    const auto   solid        = sewToSolid(Shape::toBRep(mesh));
    const double volumeBefore = volumeOf(solid.value());

    const auto pieces = scoredBspSplit(solid, 0.4, 0.4, 0.4, /*step=*/0.1);

    REQUIRE_FALSE(pieces.empty());
    double totalVolume = 0.0;
    for (const Shape& piece : pieces)
        totalVolume += volumeOf(piece.value());
    CHECK_THAT(totalVolume, WithinRel(volumeBefore, 1e-9));
}
