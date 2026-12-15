#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepGProp.hxx>
#include <BRep_Builder.hxx>
#include <GProp_GProps.hxx>
#include <Message_ProgressScope.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shell.hxx>
#include <geometry/occt/sew_to_solid.hpp>
#include <stdexcept>
#include <string>

namespace geometry::occt
{
    Shape sewToSolid(const Shape& shape, double tolerance, const ProgressRange& progress)
    {
        if (shape.isNull())
            throw std::invalid_argument("sewToSolid: shape is null");

        BRepBuilderAPI_Sewing sewing(tolerance);
        sewing.Add(shape.value());

        Message_ProgressScope scope(progress, "Sew to solid", 1);
        sewing.Perform(scope.Next());
        if (scope.UserBreak())
            throw std::runtime_error("sewToSolid: cancelled");

        if (sewing.NbFreeEdges() > 0)
            throw std::runtime_error("sewToSolid: shape is not watertight (" + std::to_string(sewing.NbFreeEdges())
                                      + " free edge(s), i.e. a hole): repair it before cutting");
        if (sewing.NbMultipleEdges() > 0)
            throw std::runtime_error("sewToSolid: shape is non-manifold (" + std::to_string(sewing.NbMultipleEdges())
                                      + " edge(s) shared by more than two faces, i.e. duplicated geometry): repair "
                                        "it before cutting");

        const TopoDS_Shape& sewed = sewing.SewedShape();
        if (sewed.IsNull())
            throw std::runtime_error("sewToSolid: sewing produced nothing");

        BRep_Builder    builder;
        TopoDS_Compound result;
        builder.MakeCompound(result);

        int shellCount = 0;
        for (TopExp_Explorer it(sewed, TopAbs_SHELL); it.More(); it.Next())
        {
            ++shellCount;
            BRepBuilderAPI_MakeSolid solidMaker(TopoDS::Shell(it.Current()));
            if (!solidMaker.IsDone())
                throw std::runtime_error("sewToSolid: failed to close a sewn shell into a solid");

            // A closed, consistently outward-facing solid always integrates to a
            // positive volume; a negative one means its faces are wound the wrong
            // way (inverted normals) - same validate-don't-silently-fix stance as
            // the free/multiple edge checks above.
            GProp_GProps massProps;
            BRepGProp::VolumeProperties(solidMaker.Solid(), massProps);
            if (massProps.Mass() < 0.0)
                throw std::runtime_error("sewToSolid: a solid has inverted normals (negative volume): repair it "
                                         "before cutting");

            builder.Add(result, solidMaker.Solid());
        }
        if (shellCount == 0)
            throw std::runtime_error("sewToSolid: sewing did not produce a closed shell");

        return Shape(result);
    }
} // namespace geometry::occt
