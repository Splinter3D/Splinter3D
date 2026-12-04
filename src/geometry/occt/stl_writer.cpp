#include "stl_writer.hpp"

#include <BRepBuilderAPI_Copy.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Builder.hxx>
#include <IMeshTools_Parameters.hxx>
#include <Message_ProgressScope.hxx>
#include <StlAPI_Writer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS_Compound.hxx>
#include <fstream>

namespace geometry::occt
{
    bool writeSTL(const std::vector<PlacedShape>& shapes,
                  const std::filesystem::path&    path,
                  const ProgressRange&            progress)
    {
        if (shapes.empty())
            return false;

        // Every shape, each placed where asked, in one compound. Moved() only
        // attaches a location to the shared geometry; the writer applies it to
        // the triangles it outputs. Mesh shapes are written as they are; only
        // shapes without a mesh (e.g. results of B-Rep operations) need
        // meshing first.
        const BRep_Builder builder;
        TopoDS_Compound    exported;
        TopoDS_Compound    brepParts;
        builder.MakeCompound(exported);
        builder.MakeCompound(brepParts);
        bool hasBRep = false;
        for (const auto& [shape, transform] : shapes)
        {
            const TopoDS_Shape placed = shape->value().Moved(TopLoc_Location(toTrsf(transform)));
            if (!shape->mesh().IsNull())
                builder.Add(exported, placed);
            else
            {
                builder.Add(brepParts, placed);
                hasBRep = true;
            }
        }

        Message_ProgressScope scope(progress, "Export STL", 2);
        const auto            meshing = scope.Next();
        if (hasBRep)
        {
            // Meshing replaces the faces' triangulations, and the shapes are
            // shared with the scene and the viewer (and other exports, on
            // other threads): work on a deep copy, meshes included.
            BRepBuilderAPI_Copy copier(brepParts, /*copyGeom=*/true, /*copyMesh=*/true);
            const TopoDS_Shape  copy = copier.Shape();

            // StlAPI_Writer only exports faces that already carry a
            // triangulation: mesh them (a no-op where fine enough). 0.01 is
            // relative to each edge's size.
            IMeshTools_Parameters parameters;
            parameters.Deflection = 0.01;
            parameters.Relative   = true;
            parameters.Angle      = 0.5;
            parameters.InParallel = false;
            const BRepMesh_IncrementalMesh mesher(copy, parameters, meshing);
            if (scope.UserBreak())
                return false;
            builder.Add(exported, copy);
        }

        bool written = false;
        {
            StlAPI_Writer writer;
            std::ofstream stream(path, writer.ASCIIMode() ? std::ios::out : std::ios::out | std::ios::binary);
            written = stream && writer.Write(exported, stream, scope.Next()) && stream.flush().good();
        }
        return written && !scope.UserBreak();
    }
} // namespace geometry::occt
