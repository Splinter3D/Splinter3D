#include "geometry/occt/shape.hpp"
#include "geometry/occt/stl_reader.hpp"
#include "geometry/occt/stl_writer.hpp"
#include "platform/threading/dispatcher.hpp"
#include "support/progress_probe.hpp"
#include "support/temp_dir.hpp"

#include <Poly_Triangulation.hxx>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>
#include <iterator>
#include <string>
#include <vector>

using Catch::Matchers::WithinAbs;
using geometry::occt::PlacedShape;
using geometry::occt::Shape;
using geometry::occt::Transform;
using geometry::occt::writeSTL;

namespace
{
    const std::filesystem::path kAssets = std::filesystem::path(SPLINTER3D_TEST_ASSETS_DIR) / "stl";

    void dispatcherParallelFor(std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body)
    {
        platform::threading::Dispatcher::getInstance().parallelFor(first, last, body);
    }

    std::vector<char> readAll(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    // Facet index's 12 floats (normal, then corners), as doubles.
    std::array<double, 12> facet(const std::vector<char>& bytes, std::size_t index)
    {
        std::array<float, 12> values{};
        std::memcpy(values.data(), bytes.data() + 84 + 50 * index, sizeof(values));
        std::array<double, 12> result{};
        for (std::size_t i = 0; i < values.size(); ++i)
            result.at(i) = static_cast<double>(values.at(i));
        return result;
    }

    // A size x size grid of squares, two triangles each, in the z = 0 plane.
    Shape grid(int size)
    {
        occ::handle<Poly_Triangulation> mesh = new Poly_Triangulation((size + 1) * (size + 1), 2 * size * size, false);
        const auto                      node = [size](int x, int y) { return y * (size + 1) + x + 1; };
        for (int y = 0; y <= size; ++y)
            for (int x = 0; x <= size; ++x)
                mesh->SetNode(node(x, y), gp_Pnt(x, y, 0.0));
        int triangle = 0;
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
            {
                mesh->SetTriangle(++triangle, Poly_Triangle(node(x, y), node(x + 1, y), node(x + 1, y + 1)));
                mesh->SetTriangle(++triangle, Poly_Triangle(node(x, y), node(x + 1, y + 1), node(x, y + 1)));
            }
        return Shape::fromMesh(mesh);
    }
} // namespace

TEST_CASE("writeSTL: writes a binary STL, triangles placed, with their normals", "[geometry][stl]")
{
    const tests::support::TempDir dir;
    const auto                    output = dir.path() / "out.stl";
    const Shape                   cube   = Shape::fromSTL(kAssets / "ascii" / "cube.stl");

    REQUIRE(writeSTL({PlacedShape{&cube, Transform{.moveX = 10}}}, output));
    REQUIRE(geometry::occt::isBinarySTL(output));
    const auto bytes = readAll(output);
    CHECK(std::string(bytes.data(), 5) != "solid");
    REQUIRE(bytes.size() == 84 + 50 * 12);

    for (std::size_t i = 0; i < 12; ++i)
    {
        const auto values = facet(bytes, i);
        // A unit normal, at right angles to the triangle's edges, on the side
        // the corners turn around (right-hand rule).
        const gp_Vec normal(values[0], values[1], values[2]);
        const gp_Pnt a(values[3], values[4], values[5]);
        const gp_Pnt b(values[6], values[7], values[8]);
        const gp_Pnt c(values[9], values[10], values[11]);
        CHECK_THAT(normal.Magnitude(), WithinAbs(1.0, 1e-6));
        CHECK(normal.Dot(gp_Vec(a, b).Crossed(gp_Vec(a, c))) > 0.0);
        for (const auto& corner : {a, b, c})
            CHECK(corner.X() >= 10.0 - 1e-6);
        CHECK(bytes[84 + 50 * i + 48] == 0); // attribute word
        CHECK(bytes[84 + 50 * i + 49] == 0);
    }
    CHECK(Shape::fromSTL(output).triangleCount() == 12);
}

TEST_CASE("writeSTL: the same bytes whether spread over workers or not", "[geometry][stl]")
{
    // Over a million triangles: several write blocks, each in many chunks,
    // and a second model starting inside a block.
    const tests::support::TempDir  dir;
    const Shape                    big   = grid(730);
    const Shape                    small = grid(7);
    const std::vector<PlacedShape> shapes{{&big, Transform{}}, {&small, Transform{.moveZ = 5, .rotateX = 90}}};
    REQUIRE(big.triangleCount() > (1 << 20));

    REQUIRE(writeSTL(shapes, dir.path() / "sequential.stl"));
    bool parallel = false;
    platform::threading::Dispatcher::getInstance().run(
        "test.stl_export", [&] { parallel = writeSTL(shapes, dir.path() / "parallel.stl", {}, dispatcherParallelFor); });
    REQUIRE(parallel);

    const auto sequential = readAll(dir.path() / "sequential.stl");
    REQUIRE(sequential.size() == 84 + 50 * static_cast<std::size_t>(big.triangleCount() + small.triangleCount()));
    CHECK(readAll(dir.path() / "parallel.stl") == sequential);

    // The last triangle is the small grid's, turned upright and raised.
    const auto last = facet(sequential, static_cast<std::size_t>(big.triangleCount() + small.triangleCount()) - 1);
    CHECK_THAT(last[1], WithinAbs(-1.0, 1e-6)); // normal: +Z turned by 90 degrees around X
    CHECK_THAT(last[5], WithinAbs(5.0 + 6.0, 1e-4));
}

TEST_CASE("writeSTL: reports progress, stops when cancelled, refuses nothing to write", "[geometry][stl]")
{
    const tests::support::TempDir dir;
    const Shape                   cube = Shape::fromSTL(kAssets / "ascii" / "cube.stl");

    occ::handle<tests::support::ProgressProbe> probe = new tests::support::ProgressProbe();
    REQUIRE(writeSTL({PlacedShape{&cube, Transform{}}}, dir.path() / "out.stl", probe->Start()));
    CHECK(probe->maxPosition >= 0.99);

    occ::handle<tests::support::ProgressProbe> cancelled = new tests::support::ProgressProbe();
    cancelled->cancel                                    = true;
    CHECK_FALSE(writeSTL({PlacedShape{&cube, Transform{}}}, dir.path() / "cancelled.stl", cancelled->Start()));

    CHECK_FALSE(writeSTL({}, dir.path() / "none.stl"));
    const Shape empty;
    CHECK_FALSE(writeSTL({PlacedShape{&empty, Transform{}}}, dir.path() / "empty.stl"));
}
