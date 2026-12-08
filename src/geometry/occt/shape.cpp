#include <BRepBuilderAPI_MakeShapeOnMesh.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Message_ProgressScope.hxx>
#include <RWStl.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <algorithm>
#include <cstddef>
#include <geometry/occt/path.hpp>
#include <geometry/occt/shape.hpp>
#include <stdexcept>
#include <string>
#include <utility>

namespace geometry::occt
{
    namespace
    {
        // mesh with its nodes stored as double or float. Precision can only
        // be chosen before the nodes are allocated, hence the copy, spread
        // with parallelFor (Lucy: 14 M nodes, 28 M triangles).
        occ::handle<Poly_Triangulation> inPrecision(const occ::handle<Poly_Triangulation>& mesh,
                                                    Shape::Precision                       precision,
                                                    const ParallelFor&                     parallelFor)
        {
            const bool wantDouble = precision == Shape::Precision::Double;
            if (mesh->IsDoublePrecision() == wantDouble)
                return mesh;
            occ::handle<Poly_Triangulation> copy = new Poly_Triangulation();
            copy->SetDoublePrecision(wantDouble);
            copy->ResizeNodes(mesh->NbNodes(), false);
            copy->ResizeTriangles(mesh->NbTriangles(), false);
            constexpr std::size_t kChunk    = 1U << 16U;
            const auto            nodes     = static_cast<std::size_t>(mesh->NbNodes());
            const auto            triangles = static_cast<std::size_t>(mesh->NbTriangles());
            runParallel(parallelFor, 0, (nodes + kChunk - 1) / kChunk, [&](std::size_t chunk) {
                const std::size_t end = std::min(nodes, (chunk + 1) * kChunk);
                for (std::size_t i = chunk * kChunk; i < end; ++i)
                    copy->SetNode(static_cast<int>(i) + 1, mesh->Node(static_cast<int>(i) + 1));
            });
            runParallel(parallelFor, 0, (triangles + kChunk - 1) / kChunk, [&](std::size_t chunk) {
                const std::size_t end = std::min(triangles, (chunk + 1) * kChunk);
                for (std::size_t i = chunk * kChunk; i < end; ++i)
                    copy->SetTriangle(static_cast<int>(i) + 1, mesh->Triangle(static_cast<int>(i) + 1));
            });
            return copy;
        }
    } // namespace

    Shape Shape::fromSTL(const std::filesystem::path& path,
                         const Message_ProgressRange& progress,
                         const ParallelFor&           parallelFor,
                         Precision                    precision)
    {
        const std::string filename = toUtf8(path);
        if (filename.empty())
            throw std::invalid_argument("Cannot import an STL shape from an empty path");
        if (isBinarySTL(path))
            return fromMesh(readBinarySTL(path, progress, parallelFor, precision == Precision::Double));

        Message_ProgressScope                 scope(progress, "Import STL", 1);
        const occ::handle<Poly_Triangulation> read = RWStl::ReadFile(filename.c_str(), scope.Next());
        if (scope.UserBreak())
            throw std::runtime_error("STL import cancelled: " + filename);
        if (read.IsNull())
            throw std::runtime_error("Failed to import STL shape: " + filename);

        return fromMesh(inPrecision(read, precision, parallelFor));
    }

    std::optional<Shape::Precision> Shape::precision() const
    {
        const auto triangulation = mesh();
        if (triangulation.IsNull())
            return std::nullopt;
        return triangulation->IsDoublePrecision() ? Precision::Double : Precision::Single;
    }

    Shape Shape::withPrecision(const Shape& shape, Precision precision, const ParallelFor& parallelFor)
    {
        const auto triangulation = shape.mesh();
        if (triangulation.IsNull() || shape.precision() == precision)
            return shape;
        return fromMesh(inPrecision(triangulation, precision, parallelFor));
    }

    Shape Shape::fromMesh(const occ::handle<Poly_Triangulation>& mesh)
    {
        TopoDS_Face        face;
        const BRep_Builder builder;
        builder.MakeFace(face, mesh);
        return Shape(face);
    }

    occ::handle<Poly_Triangulation> Shape::mesh() const
    {
        if (value_.IsNull() || value_.ShapeType() != TopAbs_FACE)
            return {};
        const TopoDS_Face& face = TopoDS::Face(value_);
        TopLoc_Location    location;
        if (!BRep_Tool::Surface(face, location).IsNull())
            return {};
        return BRep_Tool::Triangulation(face, location);
    }

    int Shape::triangleCount() const
    {
        int count = 0;
        for (TopExp_Explorer it(value_, TopAbs_FACE); it.More(); it.Next())
        {
            TopLoc_Location location;
            const auto      triangulation = BRep_Tool::Triangulation(TopoDS::Face(it.Current()), location);
            if (!triangulation.IsNull())
                count += triangulation->NbTriangles();
        }
        return count;
    }

    Shape Shape::toBRep(const Shape& mesh, const Message_ProgressRange& progress)
    {
        const auto triangulation = mesh.mesh();
        if (triangulation.IsNull())
            throw std::invalid_argument("Only a mesh shape can be converted to a B-Rep");

        Message_ProgressScope          scope(progress, "Convert to B-Rep", 1);
        BRepBuilderAPI_MakeShapeOnMesh converter(triangulation);
        converter.Build(scope.Next());
        if (scope.UserBreak())
            throw std::runtime_error("B-Rep conversion cancelled");
        if (!converter.IsDone() || converter.Shape().IsNull())
            throw std::runtime_error("B-Rep conversion failed");
        return Shape(converter.Shape());
    }
} // namespace geometry::occt
