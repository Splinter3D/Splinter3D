#include "geometry/occt/scored_bsp_split.hpp"
#include "geometry/occt/sew_to_solid.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/occt/weighted_bsp_split.hpp"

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

using Catch::Matchers::WithinRel;
using geometry::occt::scoredBspSplit;
using geometry::occt::sewToSolid;
using geometry::occt::Shape;
using geometry::occt::weightedBspSplit;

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

    // Same L-shaped fixture as scored_bsp_split_test.cpp: a 30x10x10 "long
    // arm" with a 10x10x20 "short arm" stacked on one end, chosen there
    // because WHERE you cut it actually matters (unlike a plain box).
    Shape lShape()
    {
        const TopoDS_Shape longArm  = BRepPrimAPI_MakeBox(30, 10, 10).Shape();
        const TopoDS_Shape shortArm = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 10), 10, 10, 20).Shape();
        return Shape(BRepAlgoAPI_Fuse(longArm, shortArm).Shape());
    }
} // namespace

TEST_CASE("weightedBspSplit: rejects a shape with no solid", "[geometry][weighted_bsp_split]")
{
    CHECK_THROWS_AS(weightedBspSplit(Shape{}, 10, 10, 10, 5), std::invalid_argument);
}

TEST_CASE("weightedBspSplit: rejects a non-positive maximum dimension", "[geometry][weighted_bsp_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    CHECK_THROWS_AS(weightedBspSplit(box, 0.0, 10, 10, 5), std::invalid_argument);
}

TEST_CASE("weightedBspSplit: a piece that already fits is returned as is, uncut", "[geometry][weighted_bsp_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(8, 8, 8).Shape());
    const auto  pieces = weightedBspSplit(box, 10, 10, 10, 5);

    REQUIRE(pieces.size() == 1);
    CHECK(pieces[0].value().IsSame(box.value()));
}

TEST_CASE("weightedBspSplit: gives up past maxDepth instead of looping forever", "[geometry][weighted_bsp_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(30, 10, 10).Shape());
    CHECK_THROWS_AS(weightedBspSplit(box, 10, 10, 10, 5, /*pieceCountWeight=*/1.0, /*utilizationWeight=*/0.05,
                                     /*maxDepth=*/0),
                    std::runtime_error);
}

TEST_CASE("weightedBspSplit: a step too coarse for the piece fails loudly", "[geometry][weighted_bsp_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    CHECK_THROWS_AS(weightedBspSplit(box, 4, 4, 4, /*step=*/20), std::runtime_error);
}

TEST_CASE("weightedBspSplit: trades a little utilization for noticeably fewer pieces than scoredBspSplit",
          "[geometry][weighted_bsp_split]")
{
    // step=5 is kept this fine on purpose, matching scored_bsp_split_test.cpp's
    // own comparison exactly: it is what makes scoredBspSplit tunnel into the
    // 7-piece "perfect pack" in the first place (a coarser step starves it of
    // the candidate density to find that path, and the two algorithms tie
    // instead - tried while writing this test). That fine a step is also why
    // this one test takes several seconds on its own, far more than the rest
    // of this suite - a real, currently unavoidable cost of weightedBspSplit's
    // cheap-estimate-per-candidate design (see its header).
    const Shape  shape        = sewToSolid(lShape());
    const double volumeBefore = volumeOf(shape.value());

    const auto scoredPieces   = scoredBspSplit(shape, 20, 20, 20, /*step=*/5);
    const auto weightedPieces = weightedBspSplit(shape, 20, 20, 20, /*step=*/5);

    double scoredVolume = 0.0;
    for (const Shape& piece : scoredPieces)
        scoredVolume += volumeOf(piece.value());
    double weightedVolume = 0.0;
    for (const Shape& piece : weightedPieces)
        weightedVolume += volumeOf(piece.value());
    CHECK_THAT(scoredVolume, WithinRel(volumeBefore, 1e-9));
    CHECK_THAT(weightedVolume, WithinRel(volumeBefore, 1e-9));

    INFO("scored (utilization only): " << scoredPieces.size() << " piece(s), utilization="
                                       << overallUtilization(scoredPieces));
    INFO("weighted (piece count + utilization): " << weightedPieces.size() << " piece(s), utilization="
                                                  << overallUtilization(weightedPieces));
    // scoredBspSplitTest measured 7 pieces at perfect utilization on this
    // shape; with piece count weighted 20x heavier than utilization
    // (the report's own alphas), weightedBspSplit should settle for
    // meaningfully fewer pieces instead of chasing a perfect pack.
    CHECK(weightedPieces.size() < scoredPieces.size());
}

TEST_CASE("weightedBspSplit: the full chain on an imported STL mesh", "[geometry][weighted_bsp_split]")
{
    const auto   mesh         = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    const auto   solid        = sewToSolid(Shape::toBRep(mesh));
    const double volumeBefore = volumeOf(solid.value());

    // A coarser step than scoredBspSplitTest's equivalent case on purpose:
    // weightedBspSplit's cheap-estimate-per-candidate cost (see its header)
    // makes a fine step much more expensive here than for scoredBspSplit.
    const auto pieces = weightedBspSplit(solid, 0.6, 0.6, 0.6, /*step=*/0.6);

    REQUIRE_FALSE(pieces.empty());
    double totalVolume = 0.0;
    for (const Shape& piece : pieces)
        totalVolume += volumeOf(piece.value());
    CHECK_THAT(totalVolume, WithinRel(volumeBefore, 1e-9));
}
