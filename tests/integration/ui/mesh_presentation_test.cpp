#include "geometry/occt/shape.hpp"
#include "platform/threading/dispatcher.hpp"
#include "ui/framework/occt/mesh_presentation.hpp"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <Poly_Triangulation.hxx>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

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

TEST_CASE("prepareMesh: colours from blue to red", "[integration][ui][viewer]")
{
    const Shape        shape = Shape::fromSTL(kAssets / "ascii" / "cube.stl");
    std::vector<float> shades(static_cast<std::size_t>(shape.mesh()->NbNodes()), 0.0F);
    shades[1]           = 0.5F;
    shades[2]           = 1.0F;
    shades[3]           = 7.0F; // more than all is all
    const auto prepared = prepareMesh(shape, &shades);
    REQUIRE(prepared);
    requireAsOCCT(*prepared, shape); // the rest is the same
    REQUIRE(prepared->vertices->NbAttributes == 3);
    const auto colour = [&](std::size_t v) {
        std::array<std::uint8_t, 4> rgba{};
        std::memcpy(rgba.data(), prepared->vertices->Data() + static_cast<std::size_t>(prepared->vertices->Stride) * v + 6 * sizeof(float), sizeof(rgba));
        return rgba;
    };
    CHECK(colour(0)[2] > 2 * colour(0)[0]); // blue
    CHECK(colour(1)[0] > 240);              // yellow
    CHECK(colour(1)[1] > 240);
    CHECK(colour(2)[0] > 10 * colour(2)[1]); // red
    CHECK(colour(3) == colour(2));
    CHECK(colour(0)[3] == 255);

    shades.pop_back(); // of another mesh
    CHECK(prepareMesh(shape, &shades)->vertices->NbAttributes == 2);
}

TEST_CASE("prepareMesh: sharp borders between colours", "[integration][ui][viewer][paint]")
{
    using application::service::Paint;
    const Shape shape = Shape::fromSTL(kAssets / "ascii" / "cube.stl");
    const auto  nodes = static_cast<std::size_t>(shape.mesh()->NbNodes());
    const Paint blank(static_cast<std::size_t>(shape.triangleCount()));
    const auto  at = [](const PreparedMesh& mesh, std::size_t triangle, int corner) {
        std::array<std::uint8_t, 4> rgba{};
        const auto                  vertex = static_cast<std::size_t>(mesh.indices->Index(static_cast<int>(3 * triangle) + corner));
        std::memcpy(rgba.data(), mesh.vertices->Data() + static_cast<std::size_t>(mesh.vertices->Stride) * vertex + 6 * sizeof(float), sizeof(rgba));
        return rgba;
    };

    // One colour all over: no more vertices than nodes.
    const auto plain = prepareMesh(shape, nullptr, &blank);
    REQUIRE(plain->vertices->NbAttributes == 3);
    CHECK(static_cast<std::size_t>(plain->vertices->NbElements) == nodes);

    // Each triangle has its colour at its three corners, whatever its neighbours have.
    const auto paint    = blank.with({0, 1}, application::service::Rgb{255, 0, 0}).with({2}, application::service::Rgb{0, 0, 255});
    const auto prepared = prepareMesh(shape, nullptr, &paint);
    REQUIRE(prepared);
    CHECK(static_cast<std::size_t>(prepared->vertices->NbElements) > nodes);
    for (int corner = 0; corner < 3; ++corner)
    {
        CHECK(at(*prepared, 0, corner) == std::array<std::uint8_t, 4>{255, 0, 0, 255});
        CHECK(at(*prepared, 1, corner) == std::array<std::uint8_t, 4>{255, 0, 0, 255});
        CHECK(at(*prepared, 2, corner) == std::array<std::uint8_t, 4>{0, 0, 255, 255});
        CHECK(at(*prepared, 3, corner) == at(*plain, 3, corner));
    }

    const Paint other(3); // of another mesh
    CHECK(prepareMesh(shape, nullptr, &other)->vertices->NbAttributes == 2);
}

TEST_CASE("prepareMesh: only for mesh shapes", "[integration][ui][viewer]")
{
    CHECK(prepareMesh(Shape{}) == nullptr);
    CHECK(prepareMesh(Shape::toBRep(Shape::fromSTL(kAssets / "ascii" / "cube.stl"))) == nullptr);
}
