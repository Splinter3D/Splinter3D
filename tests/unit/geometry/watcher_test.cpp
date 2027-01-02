#include "geometry/section/cut.hpp"
#include "geometry/section/joint.hpp"
#include "geometry/section/placement.hpp"
#include "geometry/section/sectioning.hpp"
#include "geometry/section/watcher.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <mutex>
#include <numbers>
#include <vector>

using Catch::Approx;
using geometry::section::Box3;
using geometry::section::Monitor;
using geometry::section::Placement;
using geometry::section::Rotation;
using geometry::section::SectionSettings;
using geometry::section::Segment;
using geometry::section::Stage;
using geometry::section::Vec3;
using tests::support::makeBox;

namespace
{
    // Writes down what it is told.
    class Notes final : public geometry::section::Watcher
    {
      public:
        void entered(Stage stage) override
        {
            const std::scoped_lock lock(mutex_);
            stages.push_back(stage);
        }

        void cut(const std::vector<Segment>& outline) override
        {
            const std::scoped_lock lock(mutex_);
            outlines.push_back(outline);
        }

        void joined(const std::vector<Vec3>& at) override
        {
            const std::scoped_lock lock(mutex_);
            joints.insert(joints.end(), at.begin(), at.end());
        }

        std::vector<Stage>                stages;
        std::vector<std::vector<Segment>> outlines;
        std::vector<Vec3>                 joints;

      private:
        std::mutex mutex_;
    };

    double lengthOf(const std::vector<Segment>& outline)
    {
        double all = 0.0;
        for (const auto& segment : outline)
            all += length(segment.to - segment.from);
        return all;
    }
} // namespace

TEST_CASE("outlineOf: goes once around what a cut made", "[unit][geometry][section]")
{
    const auto halves  = geometry::section::split(makeBox({0, 0, 0}, {40, 30, 100}), {.normal = {0.0, 0.0, 1.0}, .offset = 35.0}, 7);
    const auto outline = geometry::section::outlineOf(halves.above, 7);
    CHECK(lengthOf(outline) == Approx(140.0));
    for (const auto& segment : outline)
        CHECK((segment.from.z == Approx(35.0) && segment.to.z == Approx(35.0)));
    CHECK(geometry::section::outlineOf(halves.above, 3).empty());
}

TEST_CASE("sectionMesh: who looks on is told each step, as the model was given", "[unit][geometry][section]")
{
    // Turned, so that the cuts do not go along the axes.
    auto           mesh = makeBox({-20, -20, -150}, {20, 20, 150});
    const Rotation lean = Rotation{}.thenYaw(0.0);
    const double   c    = std::cos(0.5);
    const double   s    = std::sin(0.5);
    const Rotation turn{{Vec3{c, 0.0, s}, lean.rows[1], Vec3{-s, 0.0, c}}};
    for (auto& p : mesh.vertices)
        p = turn * p;

    SectionSettings settings;
    settings.volume = {.width = 120.0, .depth = 120.0, .height = 120.0};
    settings.joint  = geometry::section::findJointType("pegs");
    Notes   notes;
    Monitor monitor;
    monitor.watcher   = &notes;
    const auto result = geometry::section::sectionMesh(mesh, settings, monitor);

    CHECK(notes.stages == std::vector{Stage::Cutting, Stage::Joining, Stage::Finishing});
    REQUIRE(result.cuts > 0);
    CHECK(notes.outlines.size() == result.cuts);
    Box3 box;
    for (const auto& p : mesh.vertices)
        box.add(p);
    for (const auto& outline : notes.outlines)
    {
        REQUIRE_FALSE(outline.empty());
        for (const auto& segment : outline)
        {
            // On a side of the model: across it or along it, 20 mm from the middle.
            const Vec3 at = inverse(turn) * segment.from;
            CHECK(std::max(std::abs(at.x), std::abs(at.y)) == Approx(20.0).margin(1e-3));
        }
    }
    std::size_t joints = 0;
    for (const auto& connection : result.connections)
        joints += connection.joints;
    REQUIRE(joints > 0);
    CHECK(notes.joints.size() == joints);

    const auto alone = geometry::section::sectionMesh(mesh, settings);
    CHECK(alone.parts.size() == result.parts.size()); // the same, nobody looking
    CHECK(alone.cuts == result.cuts);
}

TEST_CASE("Placement: inverse and between", "[unit][geometry][section]")
{
    const Placement from{Rotation{}, {10.0, 0.0, 0.0}};
    const Placement to{Rotation{}.thenYaw(std::numbers::pi / 2.0), {10.0, 20.0, 40.0}};
    const Vec3      point{3.0, -2.0, 7.0};

    const Vec3 back = inverse(to)(to(point));
    CHECK(length(back - point) < 1e-9);

    CHECK(length(between(from, to, 0.0)(point) - from(point)) < 1e-9);
    CHECK(length(between(from, to, 1.0)(point) - to(point)) < 1e-9);
    const auto half = between(from, to, 0.5);
    CHECK(length(half.move - Vec3{10.0, 10.0, 20.0}) < 1e-9);
    const Vec3 turned = half.rotation * Vec3{1.0, 0.0, 0.0};
    CHECK(turned.x == Approx(std::numbers::sqrt2 / 2.0));
    CHECK(turned.y == Approx(std::numbers::sqrt2 / 2.0));
    CHECK(length(half(Vec3{5.0, 0.0, 0.0}) - half(Vec3{})) == Approx(5.0)); // it keeps its size on the way
}
