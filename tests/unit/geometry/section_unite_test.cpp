#include "geometry/section/error.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/triangle_tree.hpp"
#include "geometry/section/unite.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdint>
#include <functional>
#include <numbers>
#include <random>
#include <thread>
#include <vector>

using namespace geometry::section;
using Catch::Approx;
using tests::support::combine;
using tests::support::insideOut;
using tests::support::makeBox;
using tests::support::makeSphere;
using tests::support::makeTorus;

namespace
{
    Mesh moved(Mesh mesh, const Vec3& by)
    {
        for (auto& p : mesh.vertices)
            p = p + by;
        return mesh;
    }

    Mesh turned(Mesh mesh, const Rotation& rotation)
    {
        for (auto& p : mesh.vertices)
            p = rotation * p;
        return mesh;
    }

    // How many times a surface goes around a point: the solid angle it is seen under.
    double turnsAround(const Mesh& mesh, const Vec3& p)
    {
        double sum = 0.0;
        for (const auto& t : mesh.triangles)
        {
            const auto   c = mesh.corners(t);
            const Vec3   a = c[0] - p;
            const Vec3   b = c[1] - p;
            const Vec3   d = c[2] - p;
            const double l = length(a) * length(b) * length(d) + dot(a, b) * length(d) + dot(b, d) * length(a) + dot(d, a) * length(b);
            sum += 2.0 * std::atan2(dot(a, cross(b, d)), l);
        }
        return sum / (4.0 * std::numbers::pi);
    }

    bool isInside(const Mesh& mesh, const Vec3& p)
    {
        return turnsAround(mesh, p) > 0.5;
    }

    // A closed surface that is inside out nowhere and holds the same points as all of them together.
    void checkUnion(const Mesh& all, const std::vector<Mesh>& meshes, std::mt19937& random, int points = 60)
    {
        CHECK(isClosed(all));
        Box3 box;
        for (const Mesh& mesh : meshes)
            box.add(bounds(mesh));
        std::uniform_real_distribution<double> share(-0.05, 1.05);
        int                                    wrong = 0;
        for (int i = 0; i < points; ++i)
        {
            const Vec3 size = box.size();
            const Vec3 p    = box.min + Vec3{size.x * share(random), size.y * share(random), size.z * share(random)};
            const bool is   = std::ranges::any_of(meshes, [&](const Mesh& mesh) { return isInside(mesh, p); });
            wrong += std::abs(turnsAround(all, p) - (is ? 1.0 : 0.0)) < 1e-3 ? 0 : 1;
        }
        CHECK(wrong == 0);
    }

    // A solid whose corners are on a grid, so that it often has faces, edges and corners in common with others.
    Mesh randomSolid(std::mt19937& random, bool boxesOnly)
    {
        std::uniform_int_distribution<int> where(0, 5);
        std::uniform_int_distribution<int> size(1, 4);
        const Vec3                         at{static_cast<double>(where(random)), static_cast<double>(where(random)), static_cast<double>(where(random))};
        const Vec3                         by{static_cast<double>(size(random)), static_cast<double>(size(random)), static_cast<double>(size(random))};
        if (boxesOnly || size(random) < 3)
            return makeBox(at, at + by);
        return makeSphere(at, by.x, 0); // an octahedron
    }
} // namespace

TEST_CASE("Triangle tree: finds what is in a box, all of it and nothing else", "[unit][geometry][section][unite]")
{
    const Mesh                             mesh = makeTorus(20.0, 5.0, 64);
    const Box3                             part{{-30, -30, 0}, {30, 30, 3}};
    const TriangleTree                     tree(mesh, part);
    std::mt19937                           random(3);
    std::uniform_real_distribution<double> where(-30.0, 30.0);
    std::size_t                            most = 0;
    for (int i = 0; i < 200; ++i)
    {
        Box3 box;
        for (int corner = 0; corner < 2; ++corner)
            box.add(Vec3{where(random), where(random), where(random) / 6.0});
        std::vector<std::uint32_t> found;
        tree.find(box, [&](std::uint32_t t) { found.push_back(t); });
        std::ranges::sort(found);
        auto expected = trianglesIn(mesh, box);
        std::erase_if(expected, [&](std::uint32_t t) { return !boxOf(mesh, t).overlaps(part); });
        CHECK(found == expected);
        most = std::max(most, found.size());
    }
    CHECK(most > 100);

    TriangleTree(Mesh{}, part).find(part, [](std::uint32_t /*t*/) { FAIL("there is nothing to find"); });
}

TEST_CASE("unite: two boxes pushed into one another", "[unit][geometry][section][unite]")
{
    const Mesh   a   = makeBox({0, 0, 0}, {10, 10, 10});
    const Mesh   b   = makeBox({5, 4, 3}, {15, 14, 13});
    const United all = unite({a, b});
    CHECK(all.solids == 1);
    CHECK(isClosed(all.mesh));
    CHECK(volumeOf(all.mesh) == Approx(1000.0 + 1000.0 - 5.0 * 6.0 * 7.0));
    CHECK(bounds(all.mesh).max == Vec3{15, 14, 13});

    // Whichever comes first.
    CHECK(volumeOf(unite({b, a}).mesh) == Approx(volumeOf(all.mesh)));
}

TEST_CASE("unite: what touches becomes one, without what was in between", "[unit][geometry][section][unite]")
{
    SECTION("the same face")
    {
        const United all = unite({makeBox({0, 0, 0}, {10, 10, 10}), makeBox({10, 0, 0}, {20, 10, 10})});
        CHECK(all.solids == 1);
        CHECK(isClosed(all.mesh));
        CHECK(volumeOf(all.mesh) == Approx(2000.0));
        for (const auto& t : all.mesh.triangles) // nothing is left of it
        {
            const auto c = all.mesh.corners(t);
            CHECK_FALSE((c[0].x == 10.0 && c[1].x == 10.0 && c[2].x == 10.0 && length(cross(c[1] - c[0], c[2] - c[0])) > 1e-6));
        }
    }
    SECTION("a face on a larger one")
    {
        const United all = unite({makeBox({0, 0, 0}, {30, 30, 5}), makeBox({10, 10, 5}, {20, 20, 15})});
        CHECK(all.solids == 1);
        CHECK(isClosed(all.mesh));
        CHECK(volumeOf(all.mesh) == Approx(30.0 * 30.0 * 5.0 + 1000.0));
    }
    SECTION("moved apart by rounding")
    {
        const United all = unite({makeBox({0, 0, 0}, {100, 100, 33.3}), makeBox({0, 0, 33.3 + 1e-6}, {100, 100, 90})});
        CHECK(all.solids == 1);
        CHECK(volumeOf(all.mesh) == Approx(900'000.0));
    }
    SECTION("but not across a gap")
    {
        const United all = unite({makeBox({0, 0, 0}, {10, 10, 10}), makeBox({10.01, 0, 0}, {20, 10, 10})});
        CHECK(all.solids == 2);
        CHECK(isClosed(all.mesh));
        CHECK(volumeOf(all.mesh) == Approx(1999.0));
    }
}

TEST_CASE("unite: solids inside or around others, and copies", "[unit][geometry][section][unite]")
{
    const Mesh   box  = makeBox({0, 0, 0}, {30, 30, 30});
    const Mesh   ball = makeSphere({15, 15, 15}, 5.0, 3);
    const United in   = unite({ball, box});
    CHECK(in.solids == 1);
    CHECK(in.mesh.triangles.size() == 12);
    CHECK(volumeOf(in.mesh) == Approx(27'000.0));

    const United copy = unite({ball, ball});
    CHECK(copy.solids == 1);
    CHECK(volumeOf(copy.mesh) == Approx(volumeOf(ball)).epsilon(1e-6));

    // A cavity stays; a ball loose in it is another solid; one that fills it closes it.
    const Mesh   hollow = combine({box, insideOut(makeBox({5, 5, 5}, {25, 25, 25}))});
    const United loose  = unite({hollow, ball});
    CHECK(loose.solids == 2);
    CHECK(volumeOf(loose.mesh) == Approx(27'000.0 - 8000.0 + volumeOf(ball)));
    const United filled = unite({hollow, makeBox({5, 5, 5}, {25, 25, 25})});
    CHECK(filled.solids == 1);
    CHECK(isClosed(filled.mesh));
    CHECK(volumeOf(filled.mesh) == Approx(27'000.0));
}

TEST_CASE("unite: shells of one mesh pushed into one another", "[unit][geometry][section][unite]")
{
    const Mesh   figure = combine({makeBox({0, 0, 0}, {10, 10, 10}), makeBox({5, 0, 0}, {15, 10, 10}), makeBox({12, 2, 2}, {20, 8, 8})});
    const United all    = unite({figure});
    CHECK(all.solids == 1);
    CHECK(isClosed(all.mesh));
    CHECK(volumeOf(all.mesh) == Approx(1500.0 + 5.0 * 36.0));
}

TEST_CASE("unite: round solids at an angle", "[unit][geometry][section][unite]")
{
    std::mt19937            random(4);
    const Rotation          lean = rotationToZ({0.3, -0.5, 0.8});
    const std::vector<Mesh> some{makeTorus(20.0, 5.0), turned(makeTorus(20.0, 5.0), lean), moved(makeSphere({0, 0, 0}, 9.0, 3), {18, 3, 1}),
                                 turned(makeBox({-4, -4, -30}, {4, 4, 30}), lean)};
    const United            all = unite(some);
    CHECK(all.solids == 2); // the rod goes through the rings without touching them
    checkUnion(all.mesh, some, random, 300);
}

TEST_CASE("unite: refuses what has no inside", "[unit][geometry][section][unite]")
{
    Mesh open = makeBox({0, 0, 0}, {10, 10, 10});
    open.triangles.pop_back();
    try
    {
        static_cast<void>(unite({makeBox({5, 5, 5}, {15, 15, 15}), open}));
        FAIL("it was united");
    }
    catch (const SectionError& error)
    {
        CHECK(error.why == Failure::OpenSurface);
    }
    CHECK_THROWS_AS(unite({}), SectionError);

    Monitor stopped;
    stopped.cancelled = [] { return true; };
    CHECK_THROWS_AS(unite({makeBox({0, 0, 0}, {10, 10, 10}), makeBox({5, 5, 5}, {15, 15, 15})}, stopped), Cancelled);
}

TEST_CASE("unite: many boxes that share faces, edges and corners", "[unit][geometry][section][unite]")
{
    std::mt19937                       random(11);
    std::uniform_int_distribution<int> howMany(2, 7);
    for (int round = 0; round < 400; ++round)
    {
        // Counted cell by cell.
        std::array<bool, 1000> full{};
        std::vector<Mesh>      boxes;
        for (int i = howMany(random); i > 0; --i)
        {
            boxes.push_back(randomSolid(random, true));
            const Box3 box = bounds(boxes.back());
            for (std::size_t cell = 0; cell < full.size(); ++cell)
            {
                const Vec3 p{static_cast<double>(cell % 10) + 0.5, static_cast<double>(cell / 10 % 10) + 0.5, static_cast<double>(cell / 100) + 0.5};
                full[cell] = full[cell] || box.contains(Box3{p, p});
            }
        }
        const United all = unite(boxes);
        INFO("round " << round);
        REQUIRE(isClosed(all.mesh));
        REQUIRE(volumeOf(all.mesh) == Approx(static_cast<double>(std::ranges::count(full, true))).epsilon(1e-4));
    }
}

TEST_CASE("unite: solids that share slanted faces and edges", "[unit][geometry][section][unite]")
{
    std::mt19937                       random(23);
    std::uniform_int_distribution<int> howMany(2, 5);
    for (int round = 0; round < 150; ++round)
    {
        std::vector<Mesh> solids;
        for (int i = howMany(random); i > 0; --i)
            solids.push_back(randomSolid(random, false));
        INFO("round " << round);
        checkUnion(unite(solids).mesh, solids, random, 40);
    }
}

TEST_CASE("unite: the same on several threads", "[unit][geometry][section][unite]")
{
    Monitor threads;
    threads.parallelFor = [](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) {
        constexpr std::size_t     kThreads = 4;
        std::vector<std::jthread> team;
        for (std::size_t t = 0; t < kThreads; ++t)
            team.emplace_back([=, &body] {
                for (std::size_t i = first + t; i < last; i += kThreads)
                    body(i);
            });
    };
    std::vector<double> told;
    threads.progress = [&](double fraction) { told.push_back(fraction); };
    const std::vector<Mesh> some{makeTorus(20.0, 5.0, 200), makeSphere({20, 0, 0}, 8.0, 6), makeSphere({-20, 0, 2}, 8.0, 5)};
    const United            one  = unite(some);
    const United            four = unite(some, threads);
    CHECK(one.solids == 1);
    CHECK(isClosed(one.mesh));
    REQUIRE(one.mesh.triangles.size() == four.mesh.triangles.size());
    CHECK(std::ranges::equal(one.mesh.vertices, four.mesh.vertices));
    CHECK(std::ranges::equal(one.mesh.triangles, four.mesh.triangles, {}, &Triangle::v, &Triangle::v));
    CHECK(std::ranges::is_sorted(told));
    CHECK(told.back() == 1.0);
}
