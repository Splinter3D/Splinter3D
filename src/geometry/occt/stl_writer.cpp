#include "stl_writer.hpp"

#include <BRepBuilderAPI_Copy.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <IMeshTools_Parameters.hxx>
#include <Message_ProgressScope.hxx>
#include <Poly_Triangulation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <future>
#include <gp.hxx>
#include <iterator>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace geometry::occt
{
    namespace
    {
        static_assert(std::endian::native == std::endian::little, "binary STL is little-endian");

        constexpr std::size_t kHeaderSize = 84; // 80-byte comment + uint32 triangle count
        constexpr std::size_t kFacetSize  = 50; // normal, 3 vertices (12 floats), uint16 attribute
        // Triangles encoded, then written, at a time (50 MiB): bounds the
        // memory used whatever the model's size.
        constexpr std::size_t kBlockTriangles = std::size_t{1} << 20U;
        // Triangles one parallelFor call encodes.
        constexpr std::size_t kChunkTriangles = std::size_t{1} << 13U;

        // One face's triangles, and how to place them.
        struct Part
        {
            occ::handle<Poly_Triangulation> mesh;
            gp_Trsf                         placement;
            bool                            reversed = false;
            std::size_t                     first    = 0; // index of its first triangle in the file
        };

        // Every triangulated face of shape, placed at placement.
        void collectParts(const TopoDS_Shape& shape, const gp_Trsf& placement, std::vector<Part>& parts, std::size_t& triangles)
        {
            for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next())
            {
                const TopoDS_Face& face = TopoDS::Face(it.Current());
                TopLoc_Location    location;
                auto               mesh = BRep_Tool::Triangulation(face, location);
                if (mesh.IsNull() || mesh->NbTriangles() == 0)
                    continue;
                const int count = mesh->NbTriangles();
                parts.push_back({std::move(mesh), placement * location.Transformation(),
                                 face.Orientation() == TopAbs_REVERSED, triangles});
                triangles += static_cast<std::size_t>(count);
            }
        }

        void putFloat(char*& out, double value) noexcept
        {
            const auto single = static_cast<float>(value);
            std::memcpy(out, &single, sizeof(single));
            out += sizeof(single);
        }

        void putPoint(char*& out, const gp_XYZ& point) noexcept
        {
            putFloat(out, point.X());
            putFloat(out, point.Y());
            putFloat(out, point.Z());
        }

        // Encodes triangles [first, last) of the file (all in parts) at out.
        void encode(const std::vector<Part>& parts, std::size_t first, std::size_t last, char* out)
        {
            // The part holding `first`: the last one starting at or before it.
            auto part = std::prev(std::ranges::upper_bound(parts, first, std::less<>{}, &Part::first));
            for (std::size_t index = first; index < last; ++index)
            {
                while (index >= part->first + static_cast<std::size_t>(part->mesh->NbTriangles()))
                    ++part;
                int a = 0;
                int b = 0;
                int c = 0;
                part->mesh->Triangle(static_cast<int>(index - part->first) + 1).Get(a, b, c);
                if (part->reversed)
                    std::swap(b, c);
                const gp_XYZ p1     = part->mesh->Node(a).Transformed(part->placement).XYZ();
                const gp_XYZ p2     = part->mesh->Node(b).Transformed(part->placement).XYZ();
                const gp_XYZ p3     = part->mesh->Node(c).Transformed(part->placement).XYZ();
                gp_XYZ       normal = (p2 - p1).Crossed(p3 - p1);
                const double length = normal.Modulus();
                normal              = length > gp::Resolution() ? normal / length : gp_XYZ(0.0, 0.0, 0.0);

                putPoint(out, normal);
                putPoint(out, p1);
                putPoint(out, p2);
                putPoint(out, p3);
                out[0] = 0; // attribute byte count
                out[1] = 0;
                out += 2;
            }
        }

        // The faces to write, in order: mesh shapes as they are; shapes
        // without a mesh (e.g. results of B-Rep operations) meshed first.
        // Meshing replaces the faces' triangulations, and the shapes are
        // shared with the scene and the viewer (and other exports, on other
        // threads): it works on deep copies, kept in meshedCopies for as
        // long as the parts are used. Empty if cancelled.
        std::vector<Part> collectAll(const std::vector<PlacedShape>& shapes,
                                     std::vector<TopoDS_Shape>&      meshedCopies,
                                     std::size_t&                    triangles,
                                     const ProgressRange&            progress)
        {
            const auto            isBRep    = [](const PlacedShape& placed) { return !placed.shape->isNull() && placed.shape->mesh().IsNull(); };
            const auto            brepCount = std::ranges::count_if(shapes, isBRep);
            Message_ProgressScope meshing(progress, "Mesh", static_cast<double>(std::max<std::ptrdiff_t>(1, brepCount)));
            std::vector<Part>     parts;
            for (const auto& placed : shapes)
            {
                if (placed.shape->isNull())
                    continue;
                const gp_Trsf placement = toTrsf(placed.transform);
                if (!isBRep(placed))
                {
                    collectParts(placed.shape->value(), placement, parts, triangles);
                    continue;
                }
                BRepBuilderAPI_Copy copier(placed.shape->value(), /*copyGeom=*/true, /*copyMesh=*/true);
                meshedCopies.push_back(copier.Shape());
                // Only faces that carry a triangulation are written: mesh them
                // (a no-op where fine enough). 0.01 is relative to each edge's size.
                IMeshTools_Parameters parameters;
                parameters.Deflection = 0.01;
                parameters.Relative   = true;
                parameters.Angle      = 0.5;
                parameters.InParallel = true;
                const BRepMesh_IncrementalMesh mesher(meshedCopies.back(), parameters, meshing.Next());
                if (meshing.UserBreak())
                    return {};
                collectParts(meshedCopies.back(), placement, parts, triangles);
            }
            return parts;
        }

        bool writeHeader(std::ofstream& stream, std::uint32_t triangles)
        {
            std::array<char, kHeaderSize> header{};
            constexpr std::string_view    comment = "Binary STL written by Splinter3D"; // must not start with "solid"
            std::fill_n(header.begin(), 80, ' ');
            std::ranges::copy(comment, header.begin());
            std::memcpy(header.data() + 80, &triangles, sizeof(triangles));
            return static_cast<bool>(stream.write(header.data(), static_cast<std::streamsize>(header.size())));
        }

        // Encodes the triangles block by block, each spread with parallelFor,
        // and writes block k while block k + 1 is being encoded.
        bool writeFacets(std::ofstream&           stream,
                         const std::vector<Part>& parts,
                         std::size_t              triangles,
                         const ProgressRange&     progress,
                         const ParallelFor&       parallelFor)
        {
            const std::size_t                blocks = (triangles + kBlockTriangles - 1) / kBlockTriangles;
            Message_ProgressScope            writing(progress, "Write STL", static_cast<double>(blocks));
            std::array<std::vector<char>, 2> buffers;
            std::future<bool>                pending;
            bool                             written = true;
            for (std::size_t block = 0; block < blocks && written && !writing.UserBreak(); ++block)
            {
                const std::size_t first = block * kBlockTriangles;
                const std::size_t last  = std::min(triangles, first + kBlockTriangles);
                auto&             bytes = buffers.at(block % 2);
                bytes.resize((last - first) * kFacetSize);
                const Split chunks{last - first, (last - first + kChunkTriangles - 1) / kChunkTriangles};
                runParallel(parallelFor, 0, chunks.parts, [&](std::size_t chunk) {
                    encode(parts, first + chunks.begin(chunk), first + chunks.begin(chunk + 1),
                           bytes.data() + chunks.begin(chunk) * kFacetSize);
                });
                if (pending.valid())
                    written = pending.get();
                if (written)
                    pending = std::async(std::launch::async, [&stream, &bytes] {
                        return static_cast<bool>(stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size())));
                    });
                writing.Next();
            }
            if (pending.valid())
                written = pending.get() && written;
            return written && !writing.UserBreak();
        }
    } // namespace

    bool writeSTL(const std::vector<PlacedShape>& shapes,
                  const std::filesystem::path&    path,
                  const ProgressRange&            progress,
                  const ParallelFor&              parallelFor)
    {
        if (shapes.empty())
            return false;

        Message_ProgressScope     scope(progress, "Export STL", 2);
        std::vector<TopoDS_Shape> meshedCopies;
        std::size_t               triangles = 0;
        const std::vector<Part>   parts     = collectAll(shapes, meshedCopies, triangles, scope.Next());
        if (parts.empty() || triangles > std::numeric_limits<std::uint32_t>::max())
            return false;

        std::ofstream stream(path, std::ios::out | std::ios::binary | std::ios::trunc);
        return stream && writeHeader(stream, static_cast<std::uint32_t>(triangles)) &&
               writeFacets(stream, parts, triangles, scope.Next(), parallelFor) && stream.flush().good() && !scope.UserBreak();
    }
} // namespace geometry::occt
