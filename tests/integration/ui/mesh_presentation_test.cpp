#include "geometry/occt/shape.hpp"
#include "platform/threading/dispatcher.hpp"
#include "ui/framework/occt/mesh_presentation.hpp"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <Poly_Triangulation.hxx>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>

using Catch::Matchers::WithinAbs;
using geometry::occt::Shape;
using ui::framework::occt::PreparedMesh;
using ui::framework::occt::prepareMesh;

namespace
{
    const std::filesystem::path kAssets = std::filesystem::path(SPLINTER3D_TEST_ASSETS_DIR) / "stl";

    // Float i (position 0-2, normal 3-5) of vertex v.
    double component(const PreparedMesh& prepared, int v, int i)
    {
        float value = 0.0F;
        std::memcpy(&value, prepared.vertices->Data() + static_cast<std::size_t>(prepared.vertices->Stride) * static_cast<std::size_t>(v) + sizeof(float) * static_cast<std::size_t>(i),
                    sizeof(value));
        return static_cast<double>(value);
    }

    // What AIS_Shape would draw: the nodes, OCCT's normals, the triangles.
    void requireAsOCCT(const PreparedMesh& prepared, const Shape& shape)
    {
        const auto mesh = shape.mesh();
        REQUIRE(prepared.vertices->NbElements == mesh->NbNodes());
        REQUIRE(prepared.indices->NbElements == 3 * mesh->NbTriangles());

        occ::handle<Poly_Triangulation> withNormals = mesh->Copy();
        withNormals->ComputeNormals();
        for (int v = 0; v < mesh->NbNodes(); ++v)
        {
            const gp_Pnt            node = mesh->Node(v + 1);
            NCollection_Vec3<float> normal;
            withNormals->Normal(v + 1, normal);
            for (int axis = 0; axis < 3; ++axis)
            {
                REQUIRE_THAT(component(prepared, v, axis), WithinAbs(node.Coord(axis + 1), 1e-5));
                REQUIRE_THAT(component(prepared, v, 3 + axis), WithinAbs(static_cast<double>(normal[axis]), 1e-5));
            }
        }
        for (int t = 1; t <= mesh->NbTriangles(); ++t)
        {
            int n[3];
            mesh->Triangle(t).Get(n[0], n[1], n[2]);
            for (int corner = 0; corner < 3; ++corner)
                REQUIRE(prepared.indices->Index(3 * (t - 1) + corner) == n[corner] - 1);
        }

        Bnd_Box box;
        BRepBndLib::Add(shape.value(), box);
        double xMin = 0.0, yMin = 0.0, zMin = 0.0, xMax = 0.0, yMax = 0.0, zMax = 0.0;
        box.Get(xMin, yMin, zMin, xMax, yMax, zMax);
        CHECK_THAT(prepared.min[0], WithinAbs(xMin, 1e-3));
        CHECK_THAT(prepared.min[2], WithinAbs(zMin, 1e-3));
        CHECK_THAT(prepared.max[1], WithinAbs(yMax, 1e-3));
    }
} // namespace

TEST_CASE("prepareMesh: the nodes, normals and triangles AIS_Shape would draw", "[integration][ui][viewer]")
{
    const std::string file = GENERATE("ascii/cube.stl", "binary/magnolia_binary.stl");
    CAPTURE(file);
    const Shape shape = Shape::fromSTL(kAssets / file);

    SECTION("on this thread")
    {
        const auto prepared = prepareMesh(shape);
        REQUIRE(prepared);
        requireAsOCCT(*prepared, shape);
    }
    SECTION("on the Dispatcher's workers")
    {
        std::shared_ptr<const PreparedMesh> prepared;
        platform::threading::Dispatcher::getInstance().run("test.display", [&] { prepared = prepareMesh(shape); });
        REQUIRE(prepared);
        requireAsOCCT(*prepared, shape);
    }
    // The shape is not changed (OCCT's own path adds normals to it).
    CHECK_FALSE(shape.mesh()->HasNormals());
}

TEST_CASE("prepareMesh: only for mesh shapes", "[integration][ui][viewer]")
{
    CHECK(prepareMesh(Shape{}) == nullptr);
    CHECK(prepareMesh(Shape::toBRep(Shape::fromSTL(kAssets / "ascii" / "cube.stl"))) == nullptr);
}
