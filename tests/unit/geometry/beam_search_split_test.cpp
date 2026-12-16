#include "geometry/occt/beam_search_split.hpp"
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
using geometry::occt::beamSearchSplit;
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

    double overallCost(const std::vector<Shape>& pieces, double pieceCountWeight, double utilizationWeight)
    {
        double totalVolume    = 0.0;
        double totalObbVolume = 0.0;
        for (const Shape& piece : pieces)
        {
            totalVolume += volumeOf(piece.value());
            totalObbVolume += obbVolumeOf(piece.value());
        }
        const double utilization = totalVolume / totalObbVolume;
        return pieceCountWeight * static_cast<double>(pieces.size()) - utilizationWeight * utilization;
    }

    // Same L-shaped fixture as scored_bsp_split_test.cpp / weighted_bsp_split_test.cpp.
    Shape lShape()
    {
        const TopoDS_Shape longArm  = BRepPrimAPI_MakeBox(30, 10, 10).Shape();
        const TopoDS_Shape shortArm = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 10), 10, 10, 20).Shape();
        return Shape(BRepAlgoAPI_Fuse(longArm, shortArm).Shape());
    }
} // namespace

TEST_CASE("beamSearchSplit: rejects a shape with no solid", "[geometry][beam_search_split]")
{
    CHECK_THROWS_AS(beamSearchSplit(Shape{}, 10, 10, 10, 5), std::invalid_argument);
}

TEST_CASE("beamSearchSplit: rejects a non-positive maximum dimension", "[geometry][beam_search_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    CHECK_THROWS_AS(beamSearchSplit(box, 0.0, 10, 10, 5), std::invalid_argument);
}

TEST_CASE("beamSearchSplit: rejects a non-positive beam width", "[geometry][beam_search_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    CHECK_THROWS_AS(beamSearchSplit(box, 10, 10, 10, 5, /*beamWidth=*/0), std::invalid_argument);
}

TEST_CASE("beamSearchSplit: a piece that already fits is returned as is, uncut", "[geometry][beam_search_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(8, 8, 8).Shape());
    const auto  pieces = beamSearchSplit(box, 10, 10, 10, 5);

    REQUIRE(pieces.size() == 1);
    CHECK(pieces[0].value().IsSame(box.value()));
}

TEST_CASE("beamSearchSplit: gives up past maxIterations instead of looping forever", "[geometry][beam_search_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(30, 10, 10).Shape());
    CHECK_THROWS_AS(beamSearchSplit(box, 10, 10, 10, 5, /*beamWidth=*/4, /*pieceCountWeight=*/1.0,
                                    /*utilizationWeight=*/0.05, /*maxIterations=*/0),
                    std::runtime_error);
}

TEST_CASE("beamSearchSplit: a step too coarse for the piece fails loudly", "[geometry][beam_search_split]")
{
    const Shape box(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    CHECK_THROWS_AS(beamSearchSplit(box, 4, 4, 4, /*step=*/20), std::runtime_error);
}

TEST_CASE("beamSearchSplit: finds a result at least as good as weightedBspSplit's one-shot estimate",
          "[geometry][beam_search_split]")
{
    const Shape  shape        = sewToSolid(lShape());
    const double volumeBefore = volumeOf(shape.value());

    const auto weightedPieces = weightedBspSplit(shape, 20, 20, 20, /*step=*/5);
    const auto beamPieces     = beamSearchSplit(shape, 20, 20, 20, /*step=*/5);

    double weightedVolume = 0.0;
    for (const Shape& piece : weightedPieces)
        weightedVolume += volumeOf(piece.value());
    double beamVolume = 0.0;
    for (const Shape& piece : beamPieces)
        beamVolume += volumeOf(piece.value());
    CHECK_THAT(weightedVolume, WithinRel(volumeBefore, 1e-9));
    CHECK_THAT(beamVolume, WithinRel(volumeBefore, 1e-9));

    const double weightedCost = overallCost(weightedPieces, 1.0, 0.05);
    const double beamCost     = overallCost(beamPieces, 1.0, 0.05);
    INFO("weighted (one-shot greedy estimate): " << weightedPieces.size() << " piece(s), cost=" << weightedCost);
    INFO("beam search (b=4, real breadth): " << beamPieces.size() << " piece(s), cost=" << beamCost);
    // beamSearchSplit explores several real partial solutions in parallel
    // instead of trusting one greedy guess per candidate (see its header) -
    // it should never do worse by the same cost function weightedBspSplit
    // itself uses.
    CHECK(beamCost <= weightedCost + 1e-9);
}

TEST_CASE("beamSearchSplit: the full chain on an imported STL mesh", "[geometry][beam_search_split]")
{
    const auto   mesh         = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    const auto   solid        = sewToSolid(Shape::toBRep(mesh));
    const double volumeBefore = volumeOf(solid.value());

    // Kept deliberately coarse relative to the 1mm cube (as little cutting as
    // possible): each beamSearchSplit iteration rescoring every piece a
    // partial solution holds so far gets expensive fast as that list grows,
    // same lesson as weighted_bsp_split_test.cpp's own STL case.
    const auto pieces = beamSearchSplit(solid, 0.6, 0.6, 0.6, /*step=*/0.6);

    REQUIRE_FALSE(pieces.empty());
    double totalVolume = 0.0;
    for (const Shape& piece : pieces)
        totalVolume += volumeOf(piece.value());
    CHECK_THAT(totalVolume, WithinRel(volumeBefore, 1e-9));
}
