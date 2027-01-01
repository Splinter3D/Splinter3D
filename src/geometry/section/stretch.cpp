#include "stretch.hpp"

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_GTransform.hxx>
#include <Bnd_Box.hxx>
#include <Poly_Triangulation.hxx>
#include <algorithm>
#include <cstddef>
#include <gp_GTrsf.hxx>
#include <gp_Mat.hxx>
#include <gp_Pnt.hxx>
#include <stdexcept>
#include <utility>
#include <vector>

namespace geometry::section
{
    namespace
    {
        constexpr std::size_t kChunk = std::size_t{1} << 16U;

        // Runs body(chunk, begin, end) on consecutive ranges covering [0, count).
        template <typename Body>
        void forChunks(const occt::ParallelFor& parallelFor, std::size_t count, const Body& body)
        {
            occt::runParallel(parallelFor, 0, (count + kChunk - 1) / kChunk, [&](std::size_t chunk) { body(chunk, chunk * kChunk, std::min(count, (chunk + 1) * kChunk)); });
        }

        Vec3 toVec3(const gp_Pnt& point)
        {
            return {point.X(), point.Y(), point.Z()};
        }

        gp_Pnt toPoint(const Vec3& point)
        {
            return {point.x, point.y, point.z};
        }
    } // namespace

    Linear Linear::after(const Linear& first) const noexcept
    {
        Linear both;
        std::ranges::transform(rows, both.rows.begin(), [&](const Vec3& row) { return first.rows[0] * row.x + first.rows[1] * row.y + first.rows[2] * row.z; });
        return both;
    }

    double Linear::volume() const noexcept
    {
        return dot(rows[0], cross(rows[1], rows[2]));
    }

    Linear Linear::inverse() const noexcept
    {
        const double share = 1.0 / volume();
        const Vec3   a     = cross(rows[1], rows[2]) * share;
        const Vec3   b     = cross(rows[2], rows[0]) * share;
        const Vec3   c     = cross(rows[0], rows[1]) * share;
        return {{Vec3{a.x, b.x, c.x}, Vec3{a.y, b.y, c.y}, Vec3{a.z, b.z, c.z}}};
    }

    Linear scaling(const Vec3& factors, const Rotation& rotation)
    {
        if (factors.x == factors.y && factors.y == factors.z) // exactly that, however it is turned
            return {{Vec3{factors.x, 0.0, 0.0}, Vec3{0.0, factors.x, 0.0}, Vec3{0.0, 0.0, factors.x}}};
        const Linear turned{rotation.rows};
        const Linear back{section::inverse(rotation).rows};
        const Linear larger{{Vec3{factors.x, 0.0, 0.0}, Vec3{0.0, factors.y, 0.0}, Vec3{0.0, 0.0, factors.z}}};
        return back.after(larger.after(turned));
    }

    occt::Shape stretched(const occt::Shape& shape, const Linear& how, const occt::ParallelFor& parallelFor)
    {
        const auto mesh = shape.mesh();
        if (mesh.IsNull())
        {
            gp_GTrsf map;
            map.SetVectorialPart(gp_Mat(how.rows[0].x, how.rows[0].y, how.rows[0].z, how.rows[1].x, how.rows[1].y, how.rows[1].z, how.rows[2].x, how.rows[2].y, how.rows[2].z));
            BRepBuilderAPI_GTransform builder(shape.value(), map, true);
            if (!builder.IsDone())
                throw std::runtime_error("The shape could not be scaled");
            return occt::Shape(builder.Shape());
        }
        const occ::handle<Poly_Triangulation> copy = new Poly_Triangulation();
        copy->SetDoublePrecision(mesh->IsDoublePrecision());
        copy->ResizeNodes(mesh->NbNodes(), false);
        copy->ResizeTriangles(mesh->NbTriangles(), false);
        forChunks(parallelFor, static_cast<std::size_t>(mesh->NbNodes()), [&](std::size_t /*chunk*/, std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i)
                copy->SetNode(static_cast<int>(i) + 1, toPoint(how * toVec3(mesh->Node(static_cast<int>(i) + 1))));
        });
        const bool isMirrored = how.volume() < 0.0; // what was outside would be inside
        forChunks(parallelFor, static_cast<std::size_t>(mesh->NbTriangles()), [&](std::size_t /*chunk*/, std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i)
            {
                auto triangle = mesh->Triangle(static_cast<int>(i) + 1);
                if (isMirrored)
                    std::swap(triangle(2), triangle(3)); // NOLINT(readability-suspicious-call-argument)
                copy->SetTriangle(static_cast<int>(i) + 1, triangle);
            }
        });
        return occt::Shape::fromMesh(copy);
    }

    Box3 boxAround(const occt::Shape& shape, const Placement& placement, const occt::ParallelFor& parallelFor)
    {
        Box3 all;
        if (shape.isNull())
            return all;
        const auto mesh = shape.mesh();
        if (mesh.IsNull())
        {
            Bnd_Box box;
            BRepBndLib::AddOptimal(occt::Shape(shape).value().Moved(TopLoc_Location(occt::toTrsf(toTransform(placement)))), box, true, false);
            if (!box.IsVoid())
            {
                all.add(toVec3(box.CornerMin()));
                all.add(toVec3(box.CornerMax()));
            }
            return all;
        }
        const auto        nodes = static_cast<std::size_t>(mesh->NbNodes());
        std::vector<Box3> boxes((nodes + kChunk - 1) / kChunk);
        forChunks(parallelFor, nodes, [&](std::size_t chunk, std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i)
                boxes[chunk].add(placement(toVec3(mesh->Node(static_cast<int>(i) + 1))));
        });
        for (const auto& box : boxes)
            all.add(box);
        return all;
    }
} // namespace geometry::section
