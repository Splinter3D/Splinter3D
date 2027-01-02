#include "geometry/section/face_fit.hpp"
#include "geometry/section/hand_joint.hpp"
#include "geometry/section/solids.hpp"
#include "geometry/section/unite.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cmath>
#include <numbers>
#include <random>
#include <stdexcept>

using namespace geometry::section;
using Catch::Approx;
using tests::support::insideOut;
using tests::support::makeBox;
using tests::support::makeSphere;
using tests::support::makeTorus;

namespace
{
    Mesh placed(Mesh mesh, const Placement& where)
    {
        std::ranges::transform(mesh.vertices, mesh.vertices.begin(), [&](const Vec3& p) { return where(p); });
        return mesh;
    }

    // Whether a point is inside: how many times the surface goes around it.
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

    // A closed surface, inside out nowhere, that holds the points it should.
    void checkCombination(const Mesh& a, const Mesh& b, Combination how, int points = 80)
    {
        const United made = combine(a, b, how);
        REQUIRE_FALSE(made.mesh.triangles.empty());
        CHECK(isClosed(made.mesh));
        Box3 box = bounds(a);
        box.add(bounds(b));
        std::mt19937                           random(7);
        std::uniform_real_distribution<double> share(-0.02, 1.02);
        int                                    wrong = 0;
        for (int i = 0; i < points; ++i)
        {
            const Vec3 size = box.size();
            const Vec3 p    = box.min + Vec3{size.x * share(random), size.y * share(random), size.z * share(random)};
            const bool inA  = turnsAround(a, p) > 0.5;
            const bool inB  = turnsAround(b, p) > 0.5;
            const bool is   = how == Combination::Without ? inA && !inB : inA && inB;
            wrong += std::abs(turnsAround(made.mesh, p) - (is ? 1.0 : 0.0)) < 1e-3 ? 0 : 1;
        }
        CHECK(wrong == 0);
    }

    bool isFlatOn(const Mesh& a, const Mesh& b, double height)
    {
        return bounds(a).max.z == Approx(height).margin(1e-6) && bounds(b).min.z == Approx(height).margin(1e-6);
    }
} // namespace

TEST_CASE("Section combine: what is left of solids taken out of each other", "[geometry][section][edit]")
{
    const auto cube = makeBox({0, 0, 0}, {20, 20, 20});
    SECTION("a corner")
    {
        const auto other = makeBox({10, 10, 10}, {30, 30, 30});
        CHECK(volumeOf(combine(cube, other, Combination::Without).mesh) == Approx(7000.0));
        CHECK(volumeOf(combine(cube, other, Combination::Common).mesh) == Approx(1000.0));
        checkCombination(cube, other, Combination::Without);
        checkCombination(cube, other, Combination::Common);
    }
    SECTION("sides they share leave nothing behind")
    {
        // Through the cube, its ends on the cube's sides.
        const auto   slot = makeBox({5, 0, 5}, {15, 20, 20});
        const United left = combine(cube, slot, Combination::Without);
        CHECK(isClosed(left.mesh));
        CHECK(left.solids == 1);
        CHECK(volumeOf(left.mesh) == Approx(8000.0 - 3000.0));
        CHECK(bounds(left.mesh).max.z == Approx(20.0));
        // Cut in two, by something as wide as it is.
        const United halves = combine(cube, makeBox({8, 0, 0}, {12, 20, 20}), Combination::Without);
        CHECK(halves.solids == 2);
        CHECK(volumeOf(halves.mesh) == Approx(8000.0 - 1600.0));
        CHECK(volumeOf(combine(cube, slot, Combination::Common).mesh) == Approx(3000.0));
    }
    SECTION("all of it, or nothing")
    {
        CHECK(combine(cube, makeBox({-1, -1, -1}, {21, 21, 21}), Combination::Without).mesh.triangles.empty());
        CHECK(combine(cube, cube, Combination::Without).mesh.triangles.empty());
        CHECK(combine(cube, makeBox({30, 0, 0}, {40, 10, 10}), Combination::Common).mesh.triangles.empty());
        CHECK(volumeOf(combine(cube, cube, Combination::Common).mesh) == Approx(8000.0));
        CHECK(volumeOf(combine(cube, makeBox({30, 0, 0}, {40, 10, 10}), Combination::Without).mesh) == Approx(8000.0));
    }
    SECTION("a cavity")
    {
        const United hollow = combine(cube, makeSphere({10, 10, 10}, 6.0), Combination::Without);
        CHECK(isClosed(hollow.mesh));
        CHECK(hollow.solids == 1);
        CHECK(volumeOf(hollow.mesh) == Approx(8000.0 - volumeOf(makeSphere({10, 10, 10}, 6.0))));
    }
    SECTION("round and slanted ones")
    {
        const Placement tilted = turnAround({0, 0, 0}, normalized({1, 2, 3}), 0.7);
        const auto      ring   = makeTorus(12.0, 4.0);
        const auto      block  = placed(makeBox({-14, -3, -9}, {2, 11, 9}), tilted);
        checkCombination(ring, block, Combination::Without);
        checkCombination(ring, block, Combination::Common);
        checkCombination(block, ring, Combination::Without);
        const double both = volumeOf(combine(ring, block, Combination::Common).mesh);
        CHECK(volumeOf(combine(ring, block, Combination::Without).mesh) == Approx(volumeOf(ring) - both));
        CHECK(volumeOf(combine(block, ring, Combination::Without).mesh) == Approx(volumeOf(block) - both));
    }
}

TEST_CASE("Section solids: closed, as large as told, standing on the ground", "[geometry][section][edit]")
{
    const double pi = std::numbers::pi;

    struct Case
    {
        Solid  solid;
        Vec3   size;
        double volume;
    };

    for (const auto& [solid, size, volume] : {Case{{SolidKind::Box, {10, 20, 30}}, {10, 20, 30}, 6000.0}, Case{{SolidKind::Cylinder, {10, 30, 0}}, {10, 10, 30}, pi * 25 * 30},
                                              Case{{SolidKind::Cone, {20, 10, 30}}, {20, 20, 30}, pi * 30 / 3 * (100 + 50 + 25)}, Case{{SolidKind::Sphere, {20, 0, 0}}, {20, 20, 20}, 4.0 / 3.0 * pi * 1000},
                                              Case{{SolidKind::Tube, {20, 10, 30}}, {20, 20, 30}, pi * 30 * (100 - 25)}})
    {
        CAPTURE(static_cast<int>(solid.kind));
        REQUIRE(solid.isPossible());
        const Mesh mesh = meshOf(solid);
        CHECK(isClosed(mesh));
        CHECK(volumeOf(mesh) == Approx(volume).epsilon(0.005));
        const Box3 box = bounds(mesh);
        CHECK(box.min.z == Approx(0.0).margin(1e-9));
        CHECK(length(box.size() - size) < 0.02);
    }
    CHECK_FALSE(Solid{SolidKind::Tube, {10, 10, 30}}.isPossible());
    CHECK_FALSE(Solid{SolidKind::Box, {10, 0, 30}}.isPossible());
    CHECK_THROWS_AS(meshOf(Solid{SolidKind::Box, {10, 0, 30}}), std::invalid_argument);

    const Mesh drilled = combine(makeBox({0, 0, 0}, {20, 20, 20}), holeAt({10, 10, 20}, {0, 0, 1}, 6.0, 12.0), Combination::Without).mesh;
    CHECK(volumeOf(drilled) == Approx(8000.0 - pi * 9 * 12).epsilon(0.001));
}

TEST_CASE("Section fit: a flat side goes against another", "[geometry][section][edit]")
{
    // An L seen from above, and what was under it: the same outline.
    const auto outline = combine(makeBox({0, 0, 0}, {40, 30, 10}), makeBox({15, 12, -1}, {41, 31, 11}), Combination::Without).mesh;
    const auto under   = placed(outline, {{}, {0, 0, -10}});
    const auto angle   = GENERATE(0.0, 0.4, 2.0, -2.9);
    CAPTURE(angle);
    const Placement away   = turnAround({5, 5, 5}, normalized({1, -2, 0.5}), angle);
    const Mesh      moving = placed(outline, {away.rotation, away.move + Vec3{70, -20, 15}});
    const Placement where{away.rotation, away.move + Vec3{70, -20, 15}};

    const FlatFace still = flatFaceAt(under, {3, 3, 0}, {0, 0, 1});
    CHECK(still.area == Approx(40.0 * 30.0 - 25.0 * 18.0));
    CHECK(still.normal.z == 1.0);
    const FlatFace face = flatFaceAt(moving, where({3, 3, 0}), where.rotation * Vec3{0, 0, -1});
    CHECK(face.area == Approx(still.area));
    CHECK(length(face.center - where(still.center)) < 1e-6);

    const auto over = faceOver(face, still);
    REQUIRE(over);
    const Mesh back = placed(moving, *over);
    CHECK(isFlatOn(under, back, 0.0));
    for (std::size_t i = 0; i < back.vertices.size(); ++i) // each corner over the one it was cut from
        CHECK(length(back.vertices[i] - outline.vertices[i]) < 1e-3);
}

TEST_CASE("Section fit: sides that are not alike only touch", "[geometry][section][edit]")
{
    const auto     table = makeBox({0, 0, 0}, {100, 60, 10});
    const auto     leg   = makeBox({200, 0, 0}, {210, 12, 40});
    const FlatFace top   = flatFaceAt(leg, {205, 5, 40}, {0, 0, 1});
    const FlatFace under = flatFaceAt(table, {20, 20, 0}, {0, 0, -1});
    CHECK_FALSE(faceOver(top, under));
    const Placement how   = faceAgainst(top, under, {20, 20, 0});
    const Mesh      there = placed(leg, how);
    CHECK(bounds(there).max.z == Approx(0.0).margin(1e-9));
    CHECK(bounds(there).center().x == Approx(20.0));
    CHECK(bounds(there).center().y == Approx(20.0));
    CHECK(length(how.rotation.rows[0] - Vec3{1, 0, 0}) < 1e-9); // no need to turn

    // A curved side: the point itself.
    const FlatFace round = flatFaceAt(makeSphere({0, 0, 0}, 10.0, 5), {0, 0, 10}, {0, 0, 1});
    CHECK(length(round.center - Vec3{0, 0, 10}) < 0.5);
    for (const Vec3& to : {Vec3{0, 0, 1}, Vec3{0, 0, -1}, Vec3{1, 0, 0}, normalized({1, 2, -3})})
        CHECK(length(turnOnto({0, 0, 1}, to) * Vec3{0, 0, 1} - to) < 1e-9);
}

TEST_CASE("Section hand joints: what sticks out of one part goes into the other", "[geometry][section][edit]")
{
    const auto below = makeBox({0, 0, 0}, {40, 30, 20});
    const auto above = makeBox({0, 0, 20}, {40, 30, 45});
    const auto kind  = GENERATE(HandJointKind::Peg, HandJointKind::SquarePeg, HandJointKind::Dowel, HandJointKind::Magnet);
    CAPTURE(static_cast<int>(kind));
    const HandJoint joint{.kind = kind, .size = 8.0, .length = kind == HandJointKind::Magnet ? 3.0 : 9.0};
    const Vec3      at{12, 11, 20};
    const auto      made = joinByHand(below, above, joint, at, {0, 0, 1});
    REQUIRE(made);
    CHECK(isClosed(made->first));
    CHECK(isClosed(made->second));
    CHECK(made->dowel.has_value() == (kind == HandJointKind::Dowel));
    const bool isPeg = kind == HandJointKind::Peg || kind == HandJointKind::SquarePeg;
    CHECK(bounds(made->first).max.z == Approx(isPeg ? 29.0 : 20.0));
    CHECK(volumeOf(made->second) < volumeOf(above));
    CHECK((volumeOf(made->first) > volumeOf(below)) == isPeg);

    // They go together, and with a gap all around: nothing is in both.
    const Mesh& inside = isPeg ? made->first : made->second;
    CHECK(combine(inside, isPeg ? made->second : made->first, Combination::Common).mesh.triangles.empty());
    if (made->dowel)
        for (const Mesh* part : {&made->first, &made->second})
            CHECK(combine(*part, *made->dowel, Combination::Common).mesh.triangles.empty());
    // The hole is around the same axis.
    const double radius = 4.0 + 0.5 * joint.clearance;
    for (const double angle : {0.0, 1.0, 2.5, 4.0})
        CHECK(turnsAround(made->second, at + Vec3{0.6 * radius * std::cos(angle), 0.6 * radius * std::sin(angle), 1.5}) == Approx(0.0).margin(1e-3));
    CHECK(turnsAround(made->second, at + Vec3{radius + 1.0, 0, 1.5}) == Approx(1.0).margin(1e-3));
    // Another one beside it: both stay.
    const auto more = joinByHand(made->first, made->second, joint, {28, 19, 20}, {0, 0, 1});
    REQUIRE(more);
    CHECK(volumeOf(above) - volumeOf(more->second) == Approx(2.0 * (volumeOf(above) - volumeOf(made->second))).epsilon(1e-3));
}

TEST_CASE("Section hand joints: not where there is no room", "[geometry][section][edit]")
{
    const auto      below = makeBox({0, 0, 0}, {40, 30, 20});
    const auto      above = makeBox({0, 0, 20}, {40, 30, 45});
    const HandJoint joint{};
    CHECK(joinByHand(below, above, joint, {20, 15, 20}, {0, 0, 1}));
    CHECK_FALSE(joinByHand(below, above, joint, {2, 15, 20}, {0, 0, 1}));                               // too close to the side
    CHECK_FALSE(joinByHand(below, makeBox({0, 0, 20}, {40, 30, 27}), joint, {20, 15, 20}, {0, 0, 1}));  // it would come out on top
    CHECK_FALSE(joinByHand(below, makeBox({0, 0, 24}, {40, 30, 50}), joint, {20, 15, 20}, {0, 0, 1}));  // they don't touch
    CHECK_FALSE(joinByHand(below, makeBox({22, 0, 20}, {60, 30, 45}), joint, {20, 15, 20}, {0, 0, 1})); // nor there
    const auto once = joinByHand(below, above, joint, {20, 15, 20}, {0, 0, 1});
    REQUIRE(once);
    CHECK_FALSE(joinByHand(once->first, once->second, joint, {22, 15, 20}, {0, 0, 1})); // over another

    CHECK(isSolidAround(below, {20, 15, 20}, {0, 0, -1}, {5.0, 0.1, 15.0}));
    CHECK_FALSE(isSolidAround(below, {20, 15, 20}, {0, 0, -1}, {5.0, 0.1, 21.0}));
    CHECK_FALSE(isSolidAround(below, {20, 15, 20}, {0, 0, -1}, {16.0, 0.1, 15.0}));
    CHECK_FALSE(isSolidAround(below, {20, 15, 20}, {0, 0, 1}, {5.0, 0.1, 15.0})); // outside
}
