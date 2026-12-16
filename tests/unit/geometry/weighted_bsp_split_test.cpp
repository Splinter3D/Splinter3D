#include "geometry/manifold/manifold_split.hpp"
#include "geometry/manifold/mesh_conversion.hpp"
#include "geometry/occt/scored_bsp_split.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/occt/weighted_bsp_split.hpp"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <filesystem>
#include <manifold/manifold.h>
#include <stdexcept>

using Catch::Matchers::WithinRel;
using geometry::manifold::fromManifold;
using geometry::manifold::meshBoundingBox;
using geometry::occt::scoredBspSplit;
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

    double obbVolumeOf(const Shape& shape)
    {
        const Bnd_OBB obb = meshBoundingBox(shape);
        return 8.0 * obb.XHSize() * obb.YHSize() * obb.ZHSize();
    }

    double overallUtilization(const std::vector<Shape>& pieces)
    {
        double totalVolume    = 0.0;
        double totalObbVolume = 0.0;
        for (const Shape& piece : pieces)
        {
            totalVolume += volumeOf(piece.value());
            totalObbVolume += obbVolumeOf(piece);
        }
        return totalVolume / totalObbVolume;
    }

    // The mesh-shape equivalent of BRepPrimAPI_MakeBox(dx, dy, dz) (see
    // bsp_split_test.cpp's own box()): built via Manifold directly since
    // weightedBspSplit() now cuts through it, not OCCT.
    Shape box(double dx, double dy, double dz)
    {
        return fromManifold(::manifold::Manifold::Cube(::manifold::vec3(dx, dy, dz)));
    }

    // Same L-shaped fixture as scored_bsp_split_test.cpp: a 30x10x10 "long
    // arm" with a 10x10x20 "short arm" stacked on one end, chosen there
    // because WHERE you cut it actually matters (unlike a plain box).
    Shape lShape()
    {
        const auto longArm  = ::manifold::Manifold::Cube(::manifold::vec3(30, 10, 10));
        const auto shortArm = ::manifold::Manifold::Cube(::manifold::vec3(10, 10, 20))
                                  .Translate(::manifold::vec3(0, 0, 10));
        return fromManifold(longArm + shortArm);
    }
} // namespace

TEST_CASE("weightedBspSplit: rejects a null shape", "[geometry][weighted_bsp_split]")
{
    CHECK_THROWS_AS(weightedBspSplit(Shape{}, 10, 10, 10, 5), std::invalid_argument);
}

TEST_CASE("weightedBspSplit: rejects a shape that is not a mesh", "[geometry][weighted_bsp_split]")
{
    const auto brep = Shape::toBRep(Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl"));
    CHECK_THROWS_AS(weightedBspSplit(brep, 10, 10, 10, 5), std::invalid_argument);
}

TEST_CASE("weightedBspSplit: rejects a non-positive maximum dimension", "[geometry][weighted_bsp_split]")
{
    CHECK_THROWS_AS(weightedBspSplit(box(10, 10, 10), 0.0, 10, 10, 5), std::invalid_argument);
}

TEST_CASE("weightedBspSplit: a piece that already fits is returned as is, uncut", "[geometry][weighted_bsp_split]")
{
    const Shape small  = box(8, 8, 8);
    const auto  pieces = weightedBspSplit(small, 10, 10, 10, 5);

    REQUIRE(pieces.size() == 1);
    CHECK(pieces[0].value().IsSame(small.value()));
}

TEST_CASE("weightedBspSplit: gives up past maxDepth instead of looping forever", "[geometry][weighted_bsp_split]")
{
    CHECK_THROWS_AS(weightedBspSplit(box(30, 10, 10), 10, 10, 10, 5, /*pieceCountWeight=*/1.0,
                                     /*utilizationWeight=*/0.05, /*maxDepth=*/0),
                    std::runtime_error);
}

TEST_CASE("weightedBspSplit: a step too coarse for the piece fails loudly", "[geometry][weighted_bsp_split]")
{
    CHECK_THROWS_AS(weightedBspSplit(box(10, 10, 10), 4, 4, 4, /*step=*/20), std::runtime_error);
}

TEST_CASE("weightedBspSplit: trades a little utilization for noticeably fewer pieces than scoredBspSplit",
          "[geometry][weighted_bsp_split]")
{
    // step=5 is kept this fine on purpose, matching scored_bsp_split_test.cpp's
    // own comparison exactly: a coarser step tends to starve scoredBspSplit of
    // the candidate density it needs to find an inefficient-but-perfect pack
    // in the first place. That fine a step is also why this one test takes
    // several seconds on its own, far more than the rest of this suite - a
    // real, currently unavoidable cost of weightedBspSplit's cheap-estimate-
    // per-candidate design (see its header).
    const Shape  shape        = lShape();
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
    // With piece count weighted 20x heavier than utilization (the report's
    // own alphas), weightedBspSplit should settle for meaningfully fewer
    // pieces than scoredBspSplit's utilization-only search on this shape.
    CHECK(weightedPieces.size() < scoredPieces.size());
}

TEST_CASE("weightedBspSplit: the full chain on an imported STL mesh", "[geometry][weighted_bsp_split]")
{
    // fromSTL() -> weightedBspSplit() directly: no toBRep()/sewToSolid()
    // needed any more now that cutting goes through Manifold instead of
    // OCCT's own booleans (see weighted_bsp_split.hpp).
    const auto   mesh         = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    const double volumeBefore = volumeOf(mesh.value());

    // A coarser step than scoredBspSplitTest's equivalent case on purpose:
    // weightedBspSplit's cheap-estimate-per-candidate cost (see its header)
    // makes a fine step much more expensive here than for scoredBspSplit.
    const auto pieces = weightedBspSplit(mesh, 0.6, 0.6, 0.6, /*step=*/0.6);

    REQUIRE_FALSE(pieces.empty());
    double totalVolume = 0.0;
    for (const Shape& piece : pieces)
        totalVolume += volumeOf(piece.value());
    CHECK_THAT(totalVolume, WithinRel(volumeBefore, 1e-9));
}
