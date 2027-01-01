#include "geometry/section/footprint.hpp"
#include "platform/threading/dispatcher.hpp"
#include "rendering/lights/baking.hpp"
#include "rendering/lights/contact_shadow.hpp"
#include "rendering/scene/scene_mesh.hpp"
#include "rendering/scene/workshop.hpp"

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <tuple>
#include <utility>
#include <vector>

using Catch::Approx;
using geometry::section::Box3;
using geometry::section::Footprint;
using geometry::section::Vec2;
using geometry::section::Vec3;
using rendering::lights::contactShadow;
using rendering::scene::Builder;
using rendering::scene::isInSight;
using rendering::scene::kNoSolid;
using rendering::scene::Material;
using rendering::scene::Piece;
using rendering::scene::Role;
using rendering::scene::Solid;
using rendering::scene::Support;
using rendering::scene::Vertex;
using rendering::scene::Workshop;
using rendering::scene::WorkshopPlan;

namespace
{
    Vec3 wide(const std::array<float, 3>& v)
    {
        return {static_cast<double>(v[0]), static_cast<double>(v[1]), static_cast<double>(v[2])};
    }

    // What a piece holds: its volume if it is closed, and whether it is. Every edge
    // has to be there once each way; corners at the same place count as one.
    std::pair<double, bool> volumeOf(const Piece& piece)
    {
        using Spot      = std::tuple<long, long, long>;
        const auto spot = [&](std::uint32_t corner) {
            const auto& p = piece.vertices[corner].position;
            return Spot{std::lround(p[0] * 1000.0F), std::lround(p[1] * 1000.0F), std::lround(p[2] * 1000.0F)};
        };
        std::map<std::pair<Spot, Spot>, int> edges;
        double                               volume = 0.0;
        for (std::size_t i = 0; i + 2 < piece.triangles.size(); i += 3)
        {
            const std::array<std::uint32_t, 3> corners{piece.triangles[i], piece.triangles[i + 1], piece.triangles[i + 2]};
            volume += dot(wide(piece.vertices[corners[0]].position), cross(wide(piece.vertices[corners[1]].position), wide(piece.vertices[corners[2]].position))) / 6.0;
            for (std::size_t k = 0; k < 3; ++k)
            {
                const Spot from = spot(corners.at(k));
                const Spot to   = spot(corners.at((k + 1) % 3));
                if (from == to)
                    continue;
                ++edges[{from, to}];
                --edges[{to, from}];
            }
        }
        return {volume, std::ranges::all_of(edges, [](const auto& edge) { return edge.second == 0; })};
    }

    // Whether the corners of every triangle face the side it is seen from.
    bool isFacingOut(const Piece& piece)
    {
        for (std::size_t i = 0; i + 2 < piece.triangles.size(); i += 3)
        {
            const Vertex& a      = piece.vertices[piece.triangles[i]];
            const Vertex& b      = piece.vertices[piece.triangles[i + 1]];
            const Vertex& c      = piece.vertices[piece.triangles[i + 2]];
            const Vec3    normal = cross(wide(b.position) - wide(a.position), wide(c.position) - wide(a.position));
            if (dot(normal, normal) > 1e-6 && dot(normal, wide(a.normal) + wide(b.normal) + wide(c.normal)) <= 0.0)
                return false;
        }
        return true;
    }

    template <typename Build>
    std::pair<Piece, std::vector<Solid>> built(const Build& build)
    {
        std::pair<Piece, std::vector<Solid>> made;
        build(Builder(made.first, made.second));
        return made;
    }

    void onThreads(std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body)
    {
        platform::threading::Dispatcher::getInstance().parallelFor(first, last, body);
    }

    Workshop make(const WorkshopPlan& plan)
    {
        return platform::threading::Dispatcher::getInstance().run("test.workshop", [&] { return rendering::scene::buildWorkshop(plan, onThreads); });
    }

    // Takes a second or so: once for all tests, in the order they need it.
    const Workshop& usual()
    {
        static const Workshop workshop = make({});
        return workshop;
    }

    double brightness(const Vertex& vertex)
    {
        return vertex.light[0] + vertex.light[1] + vertex.light[2];
    }

    // Seen from above, something flat and round that is `high` over the ground.
    Footprint disc(double radius, float high)
    {
        Footprint print;
        print.box.add(Vec3{-radius, -radius, static_cast<double>(high)});
        print.box.add(Vec3{radius, radius, static_cast<double>(high) + 10.0});
        print.columns = 40;
        print.rows    = 40;
        for (std::size_t row = 0; row < print.rows; ++row)
            for (std::size_t column = 0; column < print.columns; ++column)
            {
                const double x = (static_cast<double>(column) + 0.5) / 20.0 - 1.0;
                const double y = (static_cast<double>(row) + 0.5) / 20.0 - 1.0;
                print.lowest.push_back(x * x + y * y <= 1.0 ? high : Footprint::kNothing);
            }
        return print;
    }
} // namespace

TEST_CASE("Workshop: shapes are closed, and face outwards", "[unit][rendering][workshop]")
{
    const Material material;
    SECTION("a box")
    {
        const auto [piece, solids]    = built([&](const Builder& at) { at.box({5.0, 0.0, 10.0}, {100.0, 60.0, 30.0}, material, 2.0, 25.0); });
        const auto [volume, isClosed] = volumeOf(piece);
        CHECK(isClosed);
        CHECK(isFacingOut(piece));
        CHECK(volume == Approx(100.0 * 60.0 * 30.0).epsilon(0.02));
        CHECK(volume < 100.0 * 60.0 * 30.0); // its edges are rounded
        REQUIRE(solids.size() == 1);
        CHECK(piece.box.min.z == Approx(10.0));
        CHECK(piece.box.max.x == Approx(55.0));
    }
    SECTION("a cylinder")
    {
        const auto [piece, solids]    = built([&](const Builder& at) { at.cylinder({0.0, 0.0, 0.0}, 20.0, 50.0, material, 1.0, 64); });
        const auto [volume, isClosed] = volumeOf(piece);
        CHECK(isClosed);
        CHECK(isFacingOut(piece));
        CHECK(volume == Approx(3.14159 * 400.0 * 50.0).epsilon(0.02));
    }
    SECTION("an outline that bends inwards, turned and tilted")
    {
        const std::array<Vec2, 6> outline{{{0, 0}, {60, 0}, {60, 20}, {20, 20}, {20, 60}, {0, 60}}};
        const auto [piece, solids]    = built([&](const Builder& at) { at.at({100.0, 50.0, 20.0}, 30.0, 40.0).plate({0.0, 0.0, 0.0}, outline, 8.0, material); });
        const auto [volume, isClosed] = volumeOf(piece);
        CHECK(isClosed);
        CHECK(isFacingOut(piece));
        CHECK(volume == Approx(2000.0 * 8.0).epsilon(0.05));
    }
    SECTION("a path bent through its points")
    {
        const std::array<Vec3, 3> path{{{0, 0, 0}, {10, 0, 0}, {10, 10, 0}}};
        const auto                bent = rendering::scene::rounded(path);
        CHECK(bent.size() > path.size());
        for (const Vec3& point : path)
            CHECK(std::ranges::any_of(bent, [&](const Vec3& on) { return dot(on - point, on - point) < 1e-12; }));
    }
}

TEST_CASE("Workshop: light is stopped by what is in between", "[unit][rendering][workshop]")
{
    const auto [piece, solids] = built([](const Builder& at) {
        at.box({0.0, 0.0, 0.0}, {10.0, 10.0, 10.0}, {});
        at.cylinder({50.0, 0.0, 0.0}, 5.0, 10.0, {});
        at.at({100.0, 0.0, 0.0}, 45.0).box({0.0, 0.0, 0.0}, {10.0, 10.0, 10.0}, {});
    });
    const rendering::lights::Solids tree(solids);
    REQUIRE(solids.size() == 3);

    const Vec3 ahead{1.0, 0.0, 0.0};
    double     reach = 1000.0;
    CHECK(tree.firstHit({-100.0, 0.0, 5.0}, ahead, reach) == 0);
    CHECK(reach == Approx(95.0));
    reach = 1000.0;
    CHECK(tree.firstHit({20.0, 0.0, 5.0}, ahead, reach) == 1);
    CHECK(reach == Approx(25.0));
    reach = 1000.0;
    CHECK(tree.firstHit({60.0, 0.0, 5.0}, ahead, reach) == 2); // on its edge, as it is turned
    CHECK(reach == Approx(40.0 - 5.0 * std::sqrt(2.0)));
    reach = 1000.0;
    CHECK(tree.firstHit({-100.0, 0.0, 15.0}, ahead, reach) == kNoSolid); // over all of them

    CHECK(tree.isBlocked({-100.0, 0.0, 5.0}, ahead, 200.0));
    CHECK_FALSE(tree.isBlocked({-100.0, 0.0, 5.0}, ahead, 90.0)); // ends before the first
    CHECK(tree.isBuried({0.0, 0.0, 5.0}, kNoSolid));
    CHECK_FALSE(tree.isBuried({0.0, 0.0, 5.0}, 0)); // its own
    CHECK_FALSE(tree.isBuried({20.0, 0.0, 5.0}, kNoSolid));
}

TEST_CASE("Workshop: a table is darker under what stands on it", "[unit][rendering][workshop]")
{
    std::vector<Solid> solids;
    std::vector<Piece> pieces(2);
    pieces[0].role = Role::Shell;
    Builder(pieces[0], solids).sheet({-500.0, -500.0, 0.0}, {1000.0, 0.0, 0.0}, {0.0, 1000.0, 0.0}, {}, 50.0);
    Builder(pieces[1], solids).box({0.0, 0.0, 0.0}, {220.0, 220.0, 300.0}, {});

    rendering::lights::Setting setting;
    setting.shell.box.add(Vec3{-500.0, -500.0, 0.0});
    setting.shell.box.add(Vec3{500.0, 500.0, 1000.0});
    setting.shell.colours.fill({0.5, 0.5, 0.5});
    setting.lamps.push_back({{-200.0, 200.0, 900.0}, {400.0, 0.0, 0.0}, {0.0, -400.0, 0.0}, {5.0, 5.0, 5.0}});
    setting.usual = 100.0;
    CHECK(rendering::lights::bake(pieces, solids, setting) == 1.0);

    const auto at = [&](double x, double y) {
        const auto found = std::ranges::min_element(pieces[0].vertices, {}, [&](const Vertex& v) { return std::hypot(wide(v.position).x - x, wide(v.position).y - y); });
        return brightness(*found);
    };
    CHECK(at(0.0, 0.0) > 0.0); // under the box: not black, which would show around it
    CHECK(at(0.0, 0.0) < at(150.0, 0.0));
    CHECK(at(150.0, 0.0) < at(400.0, 0.0));

    SECTION("a room that is too bright is dimmed as a whole")
    {
        const double before = at(400.0, 0.0);
        setting.usual       = 0.1;
        const double dimmed = rendering::lights::bake(pieces, solids, setting);
        CHECK(dimmed < 1.0);
        CHECK(at(400.0, 0.0) == Approx(before * std::sqrt(dimmed)).epsilon(0.05)); // light is kept as its square root
    }
}

TEST_CASE("Workshop: everything in it can be drawn", "[unit][rendering][workshop]")
{
    const Workshop& workshop = usual();
    REQUIRE(workshop.pieces.size() > 15);
    REQUIRE(workshop.desk < workshop.pieces.size());
    std::size_t corners = 0;
    std::size_t lit     = 0;
    for (const Piece& piece : workshop.pieces)
    {
        REQUIRE_FALSE(piece.triangles.empty());
        REQUIRE(piece.triangles.size() % 3 == 0);
        REQUIRE(*std::ranges::max_element(piece.triangles) < piece.vertices.size());
        CHECK(std::ranges::all_of(piece.vertices, [](const Vertex& v) { return std::abs(dot(wide(v.normal), wide(v.normal)) - 1.0) < 1e-3; }));
        CHECK(isFacingOut(piece));
        Box3 box;
        for (const Vertex& vertex : piece.vertices)
            box.add(wide(vertex.position));
        CHECK(box.min.x == Approx(piece.box.min.x).margin(0.01));
        CHECK(box.max.z == Approx(piece.box.max.z).margin(0.01));
        corners += piece.vertices.size();
        lit += static_cast<std::size_t>(std::ranges::count_if(piece.vertices, [](const Vertex& v) { return brightness(v) > 0.0; }));
    }
    CHECK(corners < 120'000);      // drawn on modest hardware
    CHECK(lit > corners * 8 / 10); // but for what lies flat on something

    // The plate's top is where models stand.
    const auto plate = std::ranges::find_if(workshop.pieces, [&](const Piece& piece) { return piece.role == Role::Support && &piece != &workshop.pieces[workshop.desk]; });
    REQUIRE(plate != workshop.pieces.end());
    CHECK(plate->box.max.z == Approx(0.0).margin(3.0));
    CHECK(workshop.room.min.z == Approx(-775.0).margin(1.0)); // the floor: a desk and a plate lower
}

TEST_CASE("Workshop: what would hide the models is left out", "[unit][rendering][workshop]")
{
    const Workshop& workshop = usual();
    Box3            models;
    models.add(Vec3{-50.0, -50.0, 0.0});
    models.add(Vec3{50.0, 50.0, 100.0});
    const Vec3 front{0.0, -600.0, 300.0};
    const Vec3 below{0.0, -600.0, -300.0};

    const Piece& desk = workshop.pieces[workshop.desk];
    CHECK(isInSight(workshop, desk, front, models));
    CHECK_FALSE(isInSight(workshop, desk, below, models));

    for (const Piece& piece : workshop.pieces)
    {
        if (piece.role == Role::Shell)
            CHECK(isInSight(workshop, piece, below, models));
        if (piece.role != Role::OnDesk)
            continue;
        CHECK(isInSight(workshop, piece, front, models));
        CHECK_FALSE(isInSight(workshop, piece, below, models)); // goes with the desk

        // Seen from behind it, it is in the way.
        const Vec3 behind = piece.box.center() * 1.6;
        CHECK_FALSE(isInSight(workshop, piece, behind, models));
    }

    // From behind a wall, what is against it is left out too.
    const Vec3 outside{0.0, workshop.room.max.y + 2000.0, 400.0};
    const auto board = std::ranges::find_if(workshop.pieces, [&](const Piece& piece) {
        return piece.role == Role::Furniture && piece.box.max.y > workshop.room.max.y - 30.0 && piece.box.min.z > workshop.room.min.z + 500.0;
    });
    REQUIRE(board != workshop.pieces.end());
    CHECK(isInSight(workshop, *board, front, models));
    CHECK_FALSE(isInSight(workshop, *board, outside, models));
}

TEST_CASE("Workshop: models cast a shadow where they stand", "[unit][rendering][workshop]")
{
    const Footprint standing = disc(50.0, 0.0F);
    const Footprint floating = disc(50.0, 60.0F);
    const auto      at       = [](const rendering::lights::ContactShadow& shadow, double x, double y) {
        const Vec3 size = shadow.area.size();
        const auto cell = [](double off, double side, std::size_t count) { return static_cast<std::size_t>(std::lround(off / side * static_cast<double>(count - 1))); };
        return static_cast<int>(shadow.density.at(cell(y - shadow.area.min.y, size.y, shadow.rows) * shadow.columns + cell(x - shadow.area.min.x, size.x, shadow.columns)));
    };

    const std::array one{rendering::lights::Standing{&standing, {}}};
    const auto       shadow = contactShadow(one, {});
    REQUIRE(shadow.density.size() == shadow.columns * shadow.rows);
    CHECK(at(shadow, 0.0, 0.0) > 150);
    CHECK(at(shadow, 0.0, 0.0) > at(shadow, 52.0, 0.0));
    CHECK(at(shadow, 52.0, 0.0) > at(shadow, 60.0, 0.0));
    CHECK(at(shadow, shadow.area.max.x, 0.0) == 0); // ends before its edge

    const std::array high{rendering::lights::Standing{&floating, {}}};
    CHECK(at(contactShadow(high, {}), 0.0, 0.0) < at(shadow, 0.0, 0.0));

    Box3 ground;
    ground.add(Vec3{-1000.0, -1000.0, 0.0});
    ground.add(Vec3{0.0, 1000.0, 0.0});
    const auto cut = contactShadow(one, ground); // half of it is over the edge of what it stands on
    CHECK(at(cut, -20.0, 0.0) > 150);
    CHECK(at(cut, 20.0, 0.0) == 0);

    CHECK(contactShadow({}, {}).density.empty());
}
