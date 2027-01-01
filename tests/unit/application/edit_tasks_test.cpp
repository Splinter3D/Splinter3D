#include "application/service/shaping.hpp"
#include "application/tasks/edit_tasks.hpp"
#include "application/tasks/scale_tasks.hpp"
#include "application/tasks/scene_editor.hpp"
#include "application/tasks/task_manager.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/placement.hpp"
#include "support/meshes.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using application::service::Combination;
using application::service::HandJoint;
using application::service::HandJointKind;
using application::service::ModelId;
using application::service::Paint;
using application::service::SceneService;
using application::service::SolidKind;
using application::service::SurfacePoint;
using application::service::Vec3;
using application::tasks::EditReport;
using application::tasks::SceneServiceEditor;
using application::tasks::TaskManager;
using application::tasks::TaskState;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using geometry::occt::Transform;
using geometry::section::bounds;
using geometry::section::isClosed;
using geometry::section::Mesh;
using geometry::section::toShape;
using geometry::section::volumeOf;
using tests::support::makeBox;
namespace tasks = application::tasks;

namespace
{
    struct EditFixture
    {
        SceneService              scene;
        SceneServiceEditor        editor{scene};
        TaskManager               manager;
        std::optional<EditReport> report;

        ModelId add(const std::string& name, const Mesh& mesh, const Transform& where = {})
        {
            scene.add(name, toShape(mesh));
            scene.setTransform(static_cast<int>(scene.size()) - 1, where);
            return scene.models().back().id;
        }

        tasks::Edited told()
        {
            return [this](const EditReport& result) { report = result; };
        }

        // What went wrong, if something did: as the task says, and as the report does.
        std::string run(tasks::Task task)
        {
            const auto        snapshot = manager.snapshot(manager.submit(std::move(task)));
            const std::string error    = snapshot && snapshot->state == TaskState::Failed ? snapshot->error : std::string();
            REQUIRE(report);
            CHECK(report->problem == error);
            CHECK(report->models.empty() == !error.empty());
            return error;
        }

        // A model's triangles, where they are in the scene.
        Mesh meshOf(ModelId id) const
        {
            const auto* model     = scene.find(id);
            auto        mesh      = geometry::section::fromShape(model->shape);
            const auto  placement = geometry::section::fromTransform(model->transform);
            for (auto& p : mesh.vertices)
                p = placement(p);
            return mesh;
        }
    };
} // namespace

TEST_CASE_METHOD(EditFixture, "Edit tasks: a shape stands on the ground where told", "[application][tasks][edit]")
{
    const auto kind = GENERATE(SolidKind::Box, SolidKind::Cylinder, SolidKind::Cone, SolidKind::Sphere, SolidKind::Tube);
    REQUIRE(run(tasks::solidTask(scene, editor, {kind, {20, 10, 30}}, {50, -20, 7}, told())).empty());
    REQUIRE(scene.size() == 1);
    CHECK(report->models == scene.ids());
    const auto mesh = meshOf(report->models.front());
    CHECK(isClosed(mesh));
    CHECK(bounds(mesh).min.z == Approx(0.0).margin(1e-6));
    CHECK(bounds(mesh).center().x == Approx(50.0));
    CHECK(bounds(mesh).center().y == Approx(-20.0));

    report.reset();
    CHECK_THAT(run(tasks::solidTask(scene, editor, {SolidKind::Box, {0, 10, 10}}, {}, told())), ContainsSubstring("no shape of that size"));
    CHECK(scene.size() == 1);
}

TEST_CASE_METHOD(EditFixture, "Edit tasks: takes models out of another, which stays the same one", "[application][tasks][edit]")
{
    const Transform turned{.moveX = 100, .rotateZ = 90};
    const auto      base = add("base.stl", makeBox({0, 0, 0}, {40, 30, 10}), turned); // from 70 to 100 along X, from 0 to 40 along Y
    const auto      post = add("post.stl", makeBox({-5, -5, -5}, {5, 5, 20}), {.moveX = 85, .moveY = 10});
    const auto      far_ = add("far.stl", makeBox({0, 0, 0}, {5, 5, 5}), {.moveX = 300});
    const auto      task = tasks::combineTask(scene, editor, base, {{post}, Combination::Without, false});
    CHECK(task.name == "Subtract from base.stl");
    CHECK(task.writes == std::vector{base, post});

    SECTION("subtract")
    {
        REQUIRE(run(tasks::combineTask(scene, editor, base, {{post}, Combination::Without, false}, told())).empty());
        CHECK(report->models == std::vector{base});
        CHECK(scene.ids() == std::vector{base, far_});
        CHECK(volumeOf(meshOf(base)) == Approx(12'000.0 - 1000.0));
        CHECK(length(bounds(meshOf(base)).min - Vec3{70, 0, 0}) < 1e-4);
        CHECK(scene.find(base)->transform.moveX == 100.0);
    }
    SECTION("the others can be kept")
    {
        REQUIRE(run(tasks::combineTask(scene, editor, base, {{post}, Combination::Without, true}, told())).empty());
        CHECK(scene.ids() == std::vector{base, post, far_});
        CHECK(volumeOf(meshOf(post)) == Approx(2500.0));
    }
    SECTION("intersect")
    {
        REQUIRE(run(tasks::combineTask(scene, editor, base, {{post}, Combination::Common, false}, told())).empty());
        CHECK(volumeOf(meshOf(base)) == Approx(1000.0));
        CHECK(length(bounds(meshOf(base)).min - Vec3{80, 5, 0}) < 1e-4);
    }
    SECTION("what makes no sense changes nothing")
    {
        CHECK_THAT(run(tasks::combineTask(scene, editor, base, {{far_}, Combination::Without, false}, told())), ContainsSubstring("nothing to take out"));
        CHECK_THAT(run(tasks::combineTask(scene, editor, base, {{far_}, Combination::Common, false}, told())), ContainsSubstring("nothing in common"));
        CHECK_THAT(run(tasks::combineTask(scene, editor, post, {{base, post}, Combination::Without, false}, told())), ContainsSubstring("nothing would be left"));
        CHECK(scene.size() == 3);
        CHECK(volumeOf(meshOf(base)) == Approx(12'000.0));
    }
    SECTION("its colours stay")
    {
        const auto red   = application::service::Rgb{200, 30, 30};
        const auto shape = scene.find(base)->shape;
        scene.setForm(base, {shape, turned, {}, std::make_shared<const Paint>(Paint(12).with(std::vector<std::uint32_t>{0}, red))});
        REQUIRE(run(tasks::combineTask(scene, editor, base, {{post}, Combination::Without, false}, told())).empty());
        const auto* model = scene.find(base);
        REQUIRE(model->paint);
        CHECK_FALSE(model->paint->overall()); // one triangle of it only
    }
}

TEST_CASE_METHOD(EditFixture, "Edit tasks: drills where the model is clicked", "[application][tasks][edit]")
{
    const auto         block = add("block.stl", makeBox({0, 0, 0}, {40, 30, 20}), {.moveX = 10, .rotateX = 90}); // its top faces -Y
    const SurfacePoint where{{30, -20, 15}, {0, -1, 0}};
    REQUIRE(bounds(meshOf(block)).min.y == Approx(-20.0));
    REQUIRE(run(tasks::drillTask(scene, editor, block, where, {.diameter = 6.0, .depth = 8.0}, told())).empty());
    CHECK(volumeOf(meshOf(block)) == Approx(24'000.0 - std::numbers::pi * 9.0 * 8.0).epsilon(1e-4));
    REQUIRE(run(tasks::drillTask(scene, editor, block, where, {.diameter = 6.0, .depth = 0.0}, told())).empty());
    CHECK(volumeOf(meshOf(block)) == Approx(24'000.0 - std::numbers::pi * 9.0 * 20.0).epsilon(1e-4));
    CHECK_THAT(run(tasks::drillTask(scene, editor, block, where, {.diameter = 200.0, .depth = 0.0}, told())), ContainsSubstring("nothing would be left"));
    CHECK_THAT(run(tasks::drillTask(scene, editor, 99, where, {}, told())), ContainsSubstring("no longer"));
}

TEST_CASE_METHOD(EditFixture, "Edit tasks: lays a side on the ground, and turns a model", "[application][tasks][edit]")
{
    const auto block = add("block.stl", makeBox({0, 0, 0}, {40, 30, 20}), {.moveZ = 50});
    REQUIRE(run(tasks::groundTask(scene, editor, block, {{40, 10, 60}, {1, 0, 0}}, told())).empty());
    CHECK(bounds(meshOf(block)).min.z == Approx(0.0).margin(1e-5));
    CHECK(bounds(meshOf(block)).max.z == Approx(40.0));

    const auto before = bounds(meshOf(block)).center();
    REQUIRE(run(tasks::turnTask(scene, editor, block, {before, {0, 0, 1}}, 90.0, told())).empty());
    CHECK(length(bounds(meshOf(block)).center() - before) < 1e-5);
    CHECK(volumeOf(meshOf(block)) == Approx(24'000.0));
}

TEST_CASE_METHOD(EditFixture, "Edit tasks: puts a part against another, then joins them", "[application][tasks][edit]")
{
    const auto base = add("base.stl", makeBox({0, 0, 0}, {40, 30, 20}));
    const auto lid  = add("lid.stl", makeBox({0, 0, 0}, {40, 30, 15}), {.moveX = 100, .moveZ = 15, .rotateX = 180}); // upside down
    // Its side that faces down, which was its top, on the base's.
    REQUIRE(run(tasks::fitTask(scene, editor, {lid, {{120, -10, 0}, {0, 0, -1}}}, {base, {{5, 5, 20}, {0, 0, 1}}}, told())).empty());
    CHECK(report->models == std::vector{lid});
    CHECK(length(bounds(meshOf(lid)).min - Vec3{0, 0, 20}) < 1e-3);
    CHECK(length(bounds(meshOf(lid)).max - Vec3{40, 30, 35}) < 1e-3);

    const auto kind = GENERATE(HandJointKind::SquarePeg, HandJointKind::Dowel);
    HandJoint  joint{.kind = kind};
    REQUIRE(run(tasks::jointTask(scene, editor, {base, {{12, 15, 20}, {0, 0, 1}}}, lid, joint, told())).empty());
    CHECK(isClosed(meshOf(base)));
    CHECK(isClosed(meshOf(lid)));
    CHECK(volumeOf(meshOf(lid)) < 40.0 * 30.0 * 15.0 - 100.0);
    CHECK(length(bounds(meshOf(lid)).min - Vec3{0, 0, 20}) < 1e-3); // where it was
    if (kind == HandJointKind::Dowel)
    {
        REQUIRE(report->models.size() == 3);
        CHECK(scene.find(report->models.back())->name == "base dowel");
        CHECK(length(bounds(meshOf(report->models.back())).center() - Vec3{12, 15, 20}) < 1e-4);
    }
    else
        CHECK(bounds(meshOf(base)).max.z == Approx(28.0));

    joint.length = 30.0; // through the lid
    CHECK_THAT(run(tasks::jointTask(scene, editor, {base, {{28, 15, 20}, {0, 0, 1}}}, lid, joint, told())), ContainsSubstring("no room"));
}

TEST_CASE_METHOD(EditFixture, "Edit tasks: a cut through two legs closes the right way around", "[application][tasks][edit]")
{
    // Two legs of the same size: each alone would fit the other way around as well.
    const auto legs  = tests::support::combine({makeBox({0, 0, 0}, {10, 10, 20}), makeBox({50, 0, 0}, {60, 10, 20})});
    const auto top   = tests::support::combine({makeBox({0, 0, 20}, {10, 10, 30}), makeBox({50, 0, 20}, {60, 10, 30})});
    const auto below = add("below.stl", legs);
    const auto above = add("above.stl", top, {.moveX = 10, .moveY = 100, .rotateZ = 170});
    const auto where = geometry::section::fromTransform(scene.find(above)->transform);
    const auto at    = where(Vec3{5, 5, 20});
    REQUIRE(run(tasks::fitTask(scene, editor, {above, {at, {0, 0, -1}}}, {below, {{5, 5, 20}, {0, 0, 1}}}, told())).empty());
    CHECK(length(bounds(meshOf(above)).min - Vec3{0, 0, 20}) < 1e-2);
    CHECK(length(bounds(meshOf(above)).max - Vec3{60, 10, 30}) < 1e-2);
}

TEST_CASE_METHOD(EditFixture, "Edit tasks: the scene shows models that moved meanwhile", "[application][tasks][edit]")
{
    const auto block = add("block.stl", makeBox({0, 0, 0}, {40, 30, 20}));
    auto       task  = tasks::drillTask(scene, editor, block, {{20, 15, 20}, {0, 0, 1}}, {.diameter = 6.0, .depth = 8.0}, told());
    scene.setTransform(0, {.moveX = 500}); // before the task starts
    REQUIRE(run(std::move(task)).empty());
    CHECK(volumeOf(meshOf(block)) == Approx(24'000.0 - std::numbers::pi * 9.0 * 8.0).epsilon(1e-4));
}

TEST_CASE_METHOD(EditFixture, "Mirror task: as in a mirror, and not inside out", "[application][tasks][edit]")
{
    const auto left  = add("left.stl", makeBox({0, 0, 0}, {10, 10, 10}));
    const auto right = add("right.stl", makeBox({0, 0, 0}, {30, 5, 20}), {.moveX = 20, .rotateZ = 30});
    const auto axis  = GENERATE(0U, 2U);
    const auto was   = bounds(meshOf(right));
    auto       all   = bounds(meshOf(left));
    all.add(was);
    const auto task = tasks::mirrorTask(scene, editor, {left, right}, axis);
    CHECK(task.name == "Mirror 2 models");
    manager.submit(tasks::mirrorTask(scene, editor, {left, right}, axis));
    for (const auto id : {left, right})
        CHECK(volumeOf(meshOf(id)) > 0.0);
    const auto is = bounds(meshOf(right));
    if (axis == 0)
        CHECK(is.min.x == Approx(all.min.x + all.max.x - was.max.x).margin(1e-5));
    else
        CHECK(is.min.z == Approx(all.min.z + all.max.z - was.max.z).margin(1e-5));
    CHECK(is.max.y == Approx(was.max.y));
}

TEST_CASE("Measure: how far, which way, and between which sides", "[application][edit]")
{
    const auto measured = application::service::measure({{0, 0, 10}, {0, 0, 1}}, {{3, -4, 10}, {0, 0.6, -0.8}});
    CHECK(measured.distance == Approx(5.0));
    CHECK(measured.along == Vec3{3, 4, 0});
    CHECK(measured.angle == Approx(36.87).epsilon(0.001));
    CHECK(application::service::measure({{}, {0, 0, 1}}, {{0, 0, 5}, {0, 0, -1}}).angle == Approx(0.0).margin(1e-6));
}
