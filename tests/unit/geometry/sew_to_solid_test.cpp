#include "geometry/occt/sew_to_solid.hpp"
#include "geometry/occt/shape.hpp"
#include "support/progress_probe.hpp"

#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRep_Builder.hxx>
#include <GProp_GProps.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Face.hxx>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <filesystem>
#include <stdexcept>

using Catch::Matchers::WithinAbs;
using geometry::occt::sewToSolid;
using geometry::occt::Shape;

namespace
{
    const std::filesystem::path kAssets = SPLINTER3D_TEST_ASSETS_DIR;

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

    // A box with one of its 6 faces dropped: an open shell, not watertight.
    Shape openBox()
    {
        const TopoDS_Shape box = BRepPrimAPI_MakeBox(10, 10, 10).Shape();
        TopoDS_Compound    compound;
        BRep_Builder       builder;
        builder.MakeCompound(compound);
        bool skippedOne = false;
        for (TopExp_Explorer it(box, TopAbs_FACE); it.More(); it.Next())
        {
            if (!skippedOne)
            {
                skippedOne = true;
                continue;
            }
            builder.Add(compound, it.Current());
        }
        return Shape(compound);
    }
} // namespace

TEST_CASE("sewToSolid: rejects a null shape", "[geometry][sew_to_solid]")
{
    CHECK_THROWS_AS(sewToSolid(Shape{}), std::invalid_argument);
}

TEST_CASE("sewToSolid: closes a solid box's own faces back into one solid", "[geometry][sew_to_solid]")
{
    const Shape  box(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    const double volumeBefore = volumeOf(box.value());

    const auto sewn = sewToSolid(box);

    CHECK_FALSE(sewn.isNull());
    CHECK(countShapes(sewn.value(), TopAbs_SOLID) == 1);
    CHECK_THAT(volumeOf(sewn.value()), WithinAbs(volumeBefore, 1e-9));
}

TEST_CASE("sewToSolid: sews an imported STL mesh's faces into a solid", "[geometry][sew_to_solid]")
{
    // The real pipeline this is for: Shape::toBRep() builds a flat compound of
    // unsewn faces (see geometry/README.md), not a solid - sewToSolid() must
    // close it into one so connectedPieces() can later tell pieces apart.
    const auto   mesh         = Shape::fromSTL(kAssets / "stl" / "ascii" / "cube.stl");
    const auto   brep         = Shape::toBRep(mesh);
    const double volumeBefore = volumeOf(brep.value());
    REQUIRE(countShapes(brep.value(), TopAbs_SOLID) == 0); // confirms the premise

    const auto sewn = sewToSolid(brep);

    CHECK(countShapes(sewn.value(), TopAbs_SOLID) == 1);
    CHECK_THAT(volumeOf(sewn.value()), WithinAbs(volumeBefore, 1e-9));
}

TEST_CASE("sewToSolid: rejects a shape with a hole (free edges)", "[geometry][sew_to_solid]")
{
    CHECK_THROWS_AS(sewToSolid(openBox()), std::runtime_error);
}

TEST_CASE("sewToSolid: reports progress and stops when cancelled", "[geometry][sew_to_solid]")
{
    const Shape box(BRepPrimAPI_MakeBox(10, 10, 10).Shape());

    occ::handle<tests::support::ProgressProbe> probe = new tests::support::ProgressProbe();
    (void) sewToSolid(box, 1.0e-6, probe->Start());
    CHECK(probe->maxPosition >= 0.99);

    occ::handle<tests::support::ProgressProbe> cancelledProbe = new tests::support::ProgressProbe();
    cancelledProbe->cancel                                    = true;
    CHECK_THROWS_AS(sewToSolid(box, 1.0e-6, cancelledProbe->Start()), std::runtime_error);
}
