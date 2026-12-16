#include "geometry/manifold/manifold_split.hpp"
#include "geometry/manifold/mesh_conversion.hpp"
#include "geometry/occt/bsp_split.hpp"
#include "geometry/occt/scored_bsp_split.hpp"
#include "geometry/occt/shape.hpp"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <filesystem>
#include <manifold/manifold.h>
#include <stdexcept>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using geometry::manifold::fromManifold;
using geometry::manifold::meshBoundingBox;
using geometry::occt::greedyBspSplit;
using geometry::occt::scoredBspSplit;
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
    // scoredBspSplit() now cuts through it, not OCCT.
    Shape box(double dx, double dy, double dz)
    {
        return fromManifold(::manifold::Manifold::Cube(::manifold::vec3(dx, dy, dz)));
    }

    // An L-shaped mesh: a 30x10x10 "long arm" with a 10x10x20 "short arm"
    // stacked on one end, going further up in Z. Its own bounding box
    // (30x10x30) has a big empty corner the long arm doesn't reach into -
    // exactly the kind of shape where WHERE you cut starts to matter, unlike
    // a plain box (any cut through a box is equally efficient). Built
    // directly out of Manifold's own primitives and booleans, same reason.
    Shape lShape()
    {
        const auto longArm  = ::manifold::Manifold::Cube(::manifold::vec3(30, 10, 10));
        const auto shortArm = ::manifold::Manifold::Cube(::manifold::vec3(10, 10, 20))
                                  .Translate(::manifold::vec3(0, 0, 10));
        return fromManifold(longArm + shortArm);
    }
} // namespace

TEST_CASE("scoredBspSplit: rejects a null shape", "[geometry][scored_bsp_split]")
{
    CHECK_THROWS_AS(scoredBspSplit(Shape{}, 10, 10, 10, 5), std::invalid_argument);
}

TEST_CASE("scoredBspSplit: rejects a shape that is not a mesh", "[geometry][scored_bsp_split]")
{
    const auto brep = Shape::toBRep(Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl"));
    CHECK_THROWS_AS(scoredBspSplit(brep, 10, 10, 10, 5), std::invalid_argument);
}

TEST_CASE("scoredBspSplit: rejects a non-positive maximum dimension", "[geometry][scored_bsp_split]")
{
    CHECK_THROWS_AS(scoredBspSplit(box(10, 10, 10), 0.0, 10, 10, 5), std::invalid_argument);
}

TEST_CASE("scoredBspSplit: a piece that already fits is returned as is, uncut", "[geometry][scored_bsp_split]")
{
    const Shape small  = box(8, 8, 8);
    const auto  pieces = scoredBspSplit(small, 10, 10, 10, 5);

    REQUIRE(pieces.size() == 1);
    CHECK(pieces[0].value().IsSame(small.value()));
}

TEST_CASE("scoredBspSplit: gives up past maxDepth instead of looping forever", "[geometry][scored_bsp_split]")
{
    CHECK_THROWS_AS(scoredBspSplit(box(30, 10, 10), 10, 10, 10, 5, /*maxDepth=*/0), std::runtime_error);
}

TEST_CASE("scoredBspSplit: a step too coarse for the piece fails loudly", "[geometry][scored_bsp_split]")
{
    // Half-size 5 (full 10mm) along every axis once oversized relative to a
    // smaller build volume: no interior candidate exists with a 20mm step.
    CHECK_THROWS_AS(scoredBspSplit(box(10, 10, 10), 4, 4, 4, /*step=*/20), std::runtime_error);
}

TEST_CASE("scoredBspSplit: picks better cuts than greedyBspSplit's blind bisection", "[geometry][scored_bsp_split]")
{
    const Shape  shape        = lShape();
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
    // scoredBspSplit should never pick a worse-utilization result than
    // greedyBspSplit's blind bisection, by construction (it explicitly
    // searches for the best one by this exact metric).
    INFO("greedy: utilization=" << greedyUtilization << ", " << greedyPieces.size() << " piece(s)");
    INFO("scored: utilization=" << scoredUtilization << ", " << scoredPieces.size() << " piece(s)");
    CHECK(scoredUtilization >= greedyUtilization);
}

TEST_CASE("scoredBspSplit: the full chain on an imported STL mesh", "[geometry][scored_bsp_split]")
{
    // fromSTL() -> scoredBspSplit() directly: no toBRep()/sewToSolid() needed
    // any more now that cutting goes through Manifold instead of OCCT's own
    // booleans (see scored_bsp_split.hpp).
    const auto   mesh         = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    const double volumeBefore = volumeOf(mesh.value());

    const auto pieces = scoredBspSplit(mesh, 0.4, 0.4, 0.4, /*step=*/0.1);

    REQUIRE_FALSE(pieces.empty());
    double totalVolume = 0.0;
    for (const Shape& piece : pieces)
        totalVolume += volumeOf(piece.value());
    CHECK_THAT(totalVolume, WithinRel(volumeBefore, 1e-9));
}
