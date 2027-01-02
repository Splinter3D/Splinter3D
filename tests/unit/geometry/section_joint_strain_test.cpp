#include "geometry/section/joint_strain.hpp"
#include "geometry/section/sectioning.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <string_view>
#include <vector>

using namespace geometry::section;
using Catch::Approx;
using tests::support::makeBox;

namespace
{
    constexpr double      kLength = 500.0;
    constexpr std::size_t kCells  = 20'000; // fewer than usual, to be quick
    constexpr std::array  kHeld{Vec3{0, 15, 15}, Vec3{0, -15, 15}, Vec3{0, 15, -15}, Vec3{0, -15, -15}};

    // An arm 500 mm long, held by its end at x = 0.
    Mesh arm()
    {
        return makeBox({0, -25, -25}, {kLength, 25, 25});
    }

    Loads atTheEnd(const Vec3& newtons)
    {
        return {.forces = {{{kLength, 0, 0}, newtons}}, .held = {kHeld.begin(), kHeld.end()}};
    }

    SectionResult splitArm(std::string_view type, const Loads& loads)
    {
        SectionSettings settings;
        settings.volume      = {.width = 220, .depth = 220, .height = 250};
        settings.joint       = findJointType(type);
        settings.loads       = loads;
        settings.strainCells = kCells;
        return sectionMesh(arm(), settings);
    }

    std::vector<Bond> bondsOf(const SectionResult& result)
    {
        std::vector<Bond> bonds;
        for (const auto& c : result.connections)
            bonds.push_back({{c.below}, {c.above}, c.plane, c.seams});
        return bonds;
    }

    // What the joints bear under other loads, from the parts as they are printed: with the holes and the gaps of their joints.
    std::vector<BondStrain> assembled(const SectionResult& result, const Loads& loads)
    {
        std::vector<Mesh> parts;
        for (const auto& part : result.parts)
        {
            parts.push_back(part.mesh);
            for (auto& p : parts.back().vertices)
                p = part.assembled(p);
        }
        const Material plastic;
        const Strain   strain(arm(), loads, plastic, {.safety = JointSettings{}.safety, .cells = kCells});
        return strainOf(bondsOf(result), strain.field().between(parts), plastic, JointSettings{}.safety);
    }
} // namespace

TEST_CASE("Joint strain: the same from the printed parts as when the joints were designed", "[geometry][section][joint_strain]")
{
    const Vec3 push{0, 0, -60};
    for (const std::string_view type : {"pegs", "tenons", "dovetails", "dowels", "magnets"})
    {
        INFO(type);
        const auto result  = splitArm(type, atTheEnd(push));
        const auto strains = assembled(result, atTheEnd(push));
        REQUIRE_FALSE(result.connections.empty()); // those that stick out of their part take one more cut
        REQUIRE(strains.size() == result.connections.size());
        for (std::size_t i = 0; i < strains.size(); ++i)
        {
            const auto& c = result.connections[i];
            REQUIRE(strains[i].joints.size() == c.joints);
            for (std::size_t joint = 0; joint < c.joints; ++joint)
                CHECK(length(strains[i].joints[joint].at - c.at[joint]) < 1e-9);
            CHECK(length(strains[i].load - c.load) < 1e-2 * length(push));
            // 1 is all that is safe: a third of what breaks it.
            CHECK(strains[i].worst() == Approx(JointSettings{}.safety / c.safety).epsilon(0.01));
            CHECK_FALSE(strains[i].isBare);
        }
    }
}

TEST_CASE("Joint strain: what statics says goes through each joint", "[geometry][section][joint_strain]")
{
    const Vec3 push{0, 20, -60};
    const auto result  = splitArm("pegs", {});
    const auto strains = assembled(result, atTheEnd(push));
    REQUIRE(strains.size() == 2);
    const Material plastic;
    for (std::size_t i = 0; i < strains.size(); ++i)
    {
        const auto& c = result.connections[i];
        // Nothing else pushes on the arm: all of the force goes through every cut.
        CHECK(length(strains[i].load - push) < 1e-2 * length(push));
        // And it bends each by its distance to it. That, without any simulation:
        REQUIRE(c.seams.size() == 1);
        auto        seam   = c.seams.front();
        const auto& turn   = c.plane.rotation;
        const Vec3  middle = c.plane({seam.middle.x, seam.middle.y, 0.0});
        seam.load          = loadOn(std::array{Force{{kLength, 0, 0}, push}}, middle, {turn * Vec3{1, 0, 0}, turn * Vec3{0, 1, 0}, turn * Vec3{0, 0, 1}});
        const auto byHand  = stressesOf(std::array{seam}, plastic);
        REQUIRE(byHand.size() == strains[i].joints.size());
        for (std::size_t joint = 0; joint < byHand.size(); ++joint)
            CHECK(strains[i].joints[joint].strain == Approx(byHand[joint].total * JointSettings{}.safety).epsilon(0.02).margin(1e-3));
    }
    // The nearer to what holds the arm, the more it bends: as their distances to the force.
    const auto   near  = result.connections[0].at.front().x < result.connections[1].at.front().x ? 0U : 1U;
    const double ratio = (kLength - result.connections[near].at.front().x) / (kLength - result.connections[1 - near].at.front().x);
    CHECK(ratio > 1.5);
    CHECK(strains[near].worst() == Approx(ratio * strains[1 - near].worst()).epsilon(0.15)); // the sideways push does not grow
}

TEST_CASE("Joint strain: follows the force", "[geometry][section][joint_strain]")
{
    const auto result = splitArm("pegs", {});
    const auto under  = [&](const Vec3& push) {
        const auto strains = assembled(result, atTheEnd(push));
        return std::max(strains.at(0).worst(), strains.at(1).worst());
    };
    const double once = under({0, 0, -30});
    CHECK(once > 0.0);
    CHECK(under({0, 0, -90}) == Approx(3.0 * once).epsilon(1e-3));
    // The arm is as high as it is wide, and its joints are the same above and below: so is what they bear.
    CHECK(under({0, 0, 30}) == Approx(once).epsilon(0.1));
    // Pressed together, parts hold without their joints; pulled, they don't.
    const double pressed = under({-60, 0, 0});
    const double pulled  = under({60, 0, 0});
    CHECK(pressed < 0.1 * pulled);
    // Straight on, it bears far less than bent by an arm that long.
    CHECK(under({30, 0, 0}) < 0.2 * once);
}

TEST_CASE("Joint strain: parts that were cut again are one side of the cut together", "[geometry][section][joint_strain]")
{
    const Material plastic;
    Seam           seam;
    seam.area = 100.0;
    seam.rim  = {{-5, -5}, {5, 5}, {5, -5}, {-5, 5}};
    Joint joint;
    joint.strength = 20.0;
    seam.joints    = {joint};
    const std::vector bonds{Bond{.below = {0, 2}, .above = {1}, .plane = {}, .seams = {seam}}};
    const std::vector between{PartLoad{.part = 0, .other = 1, .on = {{{-1, 0, 0}, {0, 0, 10}}}},
                              PartLoad{.part = 0, .other = 2, .on = {{{0, 0, 0}, {500, 0, 0}}}},
                              PartLoad{.part = 1, .other = 2, .on = {{{1, 0, 0}, {0, 0, -10}}}}}; // the other way round
    const auto        strains = strainOf(bonds, between, plastic, 3.0);
    REQUIRE(strains.size() == 1);
    CHECK(length(strains[0].load - Vec3{0, 0, 20}) < 1e-9);
    CHECK(strains[0].worst() == Approx(3.0 * (20.0 / 20.0) / plastic.betweenLayers));

    // Without a joint, only glue can hold that.
    auto bare = bonds;
    bare[0].seams[0].joints.clear();
    CHECK(strainOf(bare, between, plastic, 3.0)[0].isBare);
    CHECK_FALSE(strainOf(bare, {}, plastic, 3.0)[0].isBare);
    CHECK(strainOf(bonds, {}, plastic, 3.0)[0].worst() == 0.0);
}

TEST_CASE("Sectioning: tells which part a point of the model is on", "[geometry][section][joint_strain]")
{
    const auto              result = splitArm("pegs", {});
    const std::vector<Vec3> points{{0, 0, 0}, {250, 25, 0}, {kLength, 0, 0}, {kLength + 50, 0, 0}};
    const auto              parts = partsAt(result.parts, points);
    REQUIRE(parts.size() == points.size());
    for (std::size_t i = 0; i < 3; ++i)
    {
        const auto& part = result.parts.at(parts[i]);
        Box3        box;
        for (const auto& p : part.mesh.vertices)
            box.add(part.assembled(p));
        CHECK(points[i].x >= box.min.x - 1e-6);
        CHECK(points[i].x <= box.max.x + 1e-6);
    }
    CHECK(parts[3] == parts[2]); // the nearest
    CHECK(partsAt(result.parts, {}).empty());
}
