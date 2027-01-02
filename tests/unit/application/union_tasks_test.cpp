#include "application/service/model_loads.hpp"
#include "application/tasks/scene_editor.hpp"
#include "application/tasks/section_tasks.hpp"
#include "application/tasks/split_history.hpp"
#include "application/tasks/task_manager.hpp"
#include "application/tasks/union_tasks.hpp"
#include "application/workflow/batch_runner.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/placement.hpp"
#include "support/manual_poster.hpp"
#include "support/meshes.hpp"
#include "support/temp_dir.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <chrono>
#include <filesystem>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using application::service::BuildVolume;
using application::service::ModelId;
using application::service::ModelLoads;
using application::service::Plane;
using application::service::SceneService;
using application::service::Vec3;
using application::tasks::SceneServiceEditor;
using application::tasks::SectionLayout;
using application::tasks::SectionOptions;
using application::tasks::SectionReport;
using application::tasks::SplitHistory;
using application::tasks::TaskManager;
using application::tasks::TaskState;
using application::tasks::UnionReport;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using geometry::occt::Transform;
using geometry::section::Box3;
using geometry::section::toShape;
using tests::support::makeBox;
using tests::support::makeSphere;
using MeshPrecision = geometry::occt::Shape::Precision;
namespace tasks     = application::tasks;

namespace
{
    const BuildVolume kPrinter{.width = 220, .depth = 220, .height = 250};

    struct UnionFixture
    {
        SceneService                 scene;
        SceneServiceEditor           editor{scene};
        TaskManager                  manager;
        std::optional<UnionReport>   united;
        std::optional<SectionReport> cut;

        ModelId add(const std::string& name, const geometry::section::Mesh& mesh, const Transform& where = {}, MeshPrecision precision = MeshPrecision::Single)
        {
            scene.add(name, toShape(mesh, precision));
            scene.setTransform(static_cast<int>(scene.size()) - 1, where);
            return scene.models().back().id;
        }

        // What went wrong, if something did.
        std::string run(tasks::Task task)
        {
            const auto snapshot = manager.snapshot(manager.submit(std::move(task)));
            return snapshot && snapshot->state == TaskState::Failed ? snapshot->error : std::string();
        }

        std::string unite(const std::vector<ModelId>& ids)
        {
            united.reset();
            return run(tasks::unionTask(scene, editor, ids, [this](const UnionReport& report) { united = report; }));
        }

        std::string cutAt(ModelId id, const Plane& plane, SectionOptions options = {.volume = kPrinter, .layout = SectionLayout::Assembled})
        {
            cut.reset();
            options.plane = plane;
            return run(tasks::sectionTask(scene, editor, id, options, [this](const SectionReport& report) { cut = report; }));
        }

        // A model's triangles, where they are in the scene.
        geometry::section::Mesh meshOf(ModelId id) const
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

TEST_CASE_METHOD(UnionFixture, "Union task: makes one model of several, where they are", "[application][tasks][section][unite]")
{
    const auto other = add("other.stl", makeBox({0, 0, 0}, {1, 1, 1}), {.moveX = 500});
    const auto base  = add("base.stl", makeBox({0, 0, 0}, {40, 40, 10}), {.moveX = 100, .rotateZ = 90});
    const auto post  = add("post.stl", makeBox({-5, -5, 0}, {5, 5, 30}), {.moveX = 80, .moveY = 20, .moveZ = 5}, MeshPrecision::Double);

    const auto task = tasks::unionTask(scene, editor, {base, post});
    CHECK(task.name == "Unite 2 models");
    CHECK(task.writes == std::vector{base, post});

    REQUIRE(unite({base, post}).empty());
    REQUIRE(united);
    CHECK(united->name == "base union");
    CHECK(united->sources == std::vector{base, post});
    CHECK(united->solids == 1);
    CHECK(scene.ids() == std::vector{other, united->model});
    CHECK(scene.names() == std::vector<std::string>{"other.stl", "base union"});

    const auto mesh = meshOf(united->model);
    CHECK(geometry::section::isClosed(mesh));
    CHECK(geometry::section::volumeOf(mesh) == Approx(16'000.0 + 25.0 * 100.0));
    const Box3 box = geometry::section::bounds(mesh);
    CHECK(length(box.min - Vec3{60, 0, 0}) < 1e-4);
    CHECK(length(box.max - Vec3{100, 40, 35}) < 1e-4);
    // It turns around its middle, and is as precise as the best of them.
    const auto& transform = scene.find(united->model)->transform;
    CHECK(transform.moveX == Approx(80.0));
    CHECK(transform.moveZ == Approx(17.5));
    CHECK(scene.find(united->model)->shape.precision() == MeshPrecision::Double);
}

TEST_CASE_METHOD(UnionFixture, "Union task: says what stays apart, and refuses what it can't do", "[application][tasks][section][unite]")
{
    const auto left  = add("left.stl", makeBox({0, 0, 0}, {10, 10, 10}));
    const auto right = add("right.stl", makeBox({0, 0, 0}, {10, 10, 10}), {.moveX = 30});
    REQUIRE(unite({left, right}).empty());
    CHECK(united->solids == 2);
    CHECK(scene.size() == 1);

    auto open = makeBox({0, 0, 0}, {50, 50, 50});
    open.triangles.pop_back();
    const auto lid  = add("lid.stl", open);
    const auto ball = add("ball.stl", makeSphere({0, 0, 0}, 9.0, 2));
    CHECK_THAT(unite({ball, lid}), ContainsSubstring("\"lid.stl\" has holes"));
    CHECK_THAT(unite({ball}), ContainsSubstring("at least two"));
    CHECK_THAT(unite({ball, left}), ContainsSubstring("no longer exists"));
    CHECK_FALSE(united);
    CHECK(scene.size() == 3);
}

TEST_CASE("Union task: runs in the background and can be cancelled", "[application][tasks][section][unite]")
{
    tests::support::ManualPoster ui;
    SceneService                 scene;
    SceneServiceEditor           editor(scene);
    TaskManager                  manager(ui.poster());
    for (const double x : {0.0, 20.0, 45.0})
        scene.add("ball.stl", toShape(makeSphere({x, 0, 0}, 15.0, 7)));
    manager.cancel(manager.submit(tasks::unionTask(scene, editor, scene.ids())));
    REQUIRE(ui.drainUntil([&] { return manager.idle(); }));
    CHECK(scene.size() == 3); // untouched

    manager.submit(tasks::unionTask(scene, editor, scene.ids()));
    CHECK(scene.size() == 3); // not on this thread
    REQUIRE(ui.drainUntil([&] { return manager.idle(); }, std::chrono::seconds(60)));
    REQUIRE(scene.size() == 1);
    CHECK(geometry::section::isClosed(geometry::section::fromShape(scene.models()[0].shape)));
}

TEST_CASE_METHOD(UnionFixture, "Cut task: cuts along a plane of the scene, and leaves the parts there", "[application][tasks][section]")
{
    const auto id     = add("beam.stl", makeBox({0, 0, 0}, {100, 30, 20}), {.moveX = 10, .moveY = 5, .rotateZ = 90});
    const auto before = geometry::section::bounds(meshOf(id));
    CHECK(tasks::sectionTask(scene, editor, id, {.volume = kPrinter, .plane = Plane{{0, 1, 0}, 40}}).name == "Cut beam.stl");

    REQUIRE(cutAt(id, {{0, 1, 0}, 40.0}).empty());
    REQUIRE(cut);
    CHECK(cut->source == id);
    CHECK(cut->byHand);
    CHECK(cut->cuts == 1);
    CHECK(cut->joints >= 1);
    CHECK(cut->warnings.empty());
    CHECK(cut->assembly);
    REQUIRE(cut->models.size() == 2);
    CHECK(scene.names() == std::vector<std::string>{"beam part 1", "beam part 2"});
    Box3 after;
    for (const auto part : cut->models)
        after.add(geometry::section::bounds(meshOf(part)));
    CHECK(length(after.min - before.min) < 1e-3);
    CHECK(length(after.max - before.max) < 1e-3);
    CHECK(geometry::section::bounds(meshOf(cut->models[1])).min.y == Approx(40.0).margin(0.05));

    // Beside it, nothing happens.
    CHECK_THAT(cutAt(cut->models[0], {{0, 1, 0}, 90.0}), ContainsSubstring("the plane does not go through"));
    CHECK(scene.size() == 2);

    // Parts too large for the printer are told.
    const auto tower = add("tower.stl", makeBox({0, 0, 0}, {50, 50, 600}));
    REQUIRE(cutAt(tower, {{0, 0, 1}, 100.0}).empty());
    REQUIRE(cut->warnings.size() == 1);
    CHECK(cut->warnings[0] == "Too large for the printer: 2.");
}

TEST_CASE_METHOD(UnionFixture, "Union task: puts the parts of a cut model back together", "[application][tasks][section][unite]")
{
    const auto   id     = add("ball.stl", makeSphere({0, 0, 0}, 30.0, 4), {.moveX = 7, .rotateX = 30});
    const double volume = geometry::section::volumeOf(meshOf(id));
    REQUIRE(cutAt(id, {{0.6, 0, 0.8}, 9.0}, {.volume = kPrinter, .joint = "", .layout = SectionLayout::Assembled}).empty());
    REQUIRE(unite(cut->models).empty());
    CHECK(united->name == "ball part 1 union");
    CHECK(united->solids == 1);
    const auto whole = meshOf(united->model);
    CHECK(geometry::section::isClosed(whole));
    CHECK(geometry::section::volumeOf(whole) == Approx(volume).epsilon(1e-4));
}

TEST_CASE_METHOD(UnionFixture, "Split history: parts cut again are put together first", "[application][tasks][section][guide]")
{
    SplitHistory history;
    const auto   cutAndTell = [&](ModelId id, double at) {
        REQUIRE(cutAt(id, {{1, 0, 0}, at}).empty());
        history.add(*cut);
        return cut->models;
    };
    const auto namesOf = [&](const std::vector<ModelId>& models) {
        std::vector<std::string> names;
        for (const auto& plan : history.plans(models))
            names.push_back(plan->name);
        return names;
    };
    using Names = std::vector<std::string>;

    const auto bar    = add("bar.stl", makeBox({0, 0, 0}, {160, 20, 20}));
    const auto rod    = add("rod.stl", makeBox({0, 50, 0}, {160, 70, 20}));
    const auto halves = cutAndTell(bar, 80);
    const auto rods   = cutAndTell(rod, 80);
    CHECK(namesOf(scene.ids()) == Names{"bar", "rod"});
    const auto first = cutAndTell(halves[0], 40);
    CHECK(namesOf(scene.ids()) == Names{"bar part 1", "bar", "rod"});
    cutAndTell(halves[1], 120);
    // No part of the whole bar is there any more, only parts of its parts.
    CHECK(namesOf(scene.ids()) == Names{"bar part 1", "bar part 2", "bar", "rod"});

    // As undoing the cuts one by one leaves the scene.
    CHECK(namesOf({first[0], first[1], halves[1], rods[0], rods[1]}) == Names{"bar part 1", "bar", "rod"});
    CHECK(namesOf({halves[0], halves[1], rods[0], rods[1]}) == Names{"bar", "rod"});
    CHECK(namesOf({bar, rod}).empty());

    history.prune({first[0]});
    CHECK(namesOf(scene.ids()) == Names{"bar part 1", "bar"});
    history.add(SectionReport{}); // nothing was cut
    CHECK(namesOf(scene.ids()).size() == 2);
}

TEST_CASE_METHOD(UnionFixture, "Model loads: those of united models go to the one they become", "[application][loads][unite]")
{
    ModelLoads loads;
    const auto base = add("base.stl", makeBox({0, 0, 0}, {40, 40, 10}), {.moveX = 100, .rotateZ = 90});
    const auto post = add("post.stl", makeBox({-5, -5, 0}, {5, 5, 30}), {.moveX = 80, .moveY = 20, .moveZ = 5});
    loads.addHold(scene, base, {70, 10, 0});
    loads.addForce(scene, post, {{80, 20, 35}, {0, 0, 1}}, {3, 0, -4});
    loads.addForce(scene, base, {{100, 20, 5}, {1, 0, 0}}, {2, 0, 0}, application::service::ForceDirection::OutOf);

    const Transform where{.moveX = 80, .moveY = 20, .moveZ = 17.5, .rotateX = 90};
    const auto      whole = add("whole.stl", makeBox({-20, -20, -20}, {20, 20, 20}), where);
    loads.merge({*scene.find(base), *scene.find(post)}, whole, where);
    const auto merged    = loads.of(whole);
    const auto placement = geometry::section::fromTransform(where);
    REQUIRE(merged.forces.size() == 2);
    REQUIRE(merged.held.size() == 1);
    CHECK(length(placement(merged.held[0]) - Vec3{70, 10, 0}) < 1e-9);
    CHECK(length(placement(merged.forces[0].at) - Vec3{100, 20, 5}) < 1e-9);
    CHECK(length(placement.rotation * merged.forces[1].newtons - Vec3{3, 0, -4}) < 1e-9);
    CHECK(loads.rows(scene, {whole})[0].way == application::service::ForceDirection::OutOf); // of the same surface
    CHECK_FALSE(loads.of(base).empty());                                                     // undoing brings it back

    const auto bare = add("bare.stl", makeBox({0, 0, 0}, {1, 1, 1}));
    loads.merge({*scene.find(bare)}, bare, {});
    CHECK(loads.of(bare).empty());
}

TEST_CASE_METHOD(UnionFixture, "Batch: cuts by hand, and unites", "[application][batch][section][unite]")
{
    const tests::support::TempDir      dir;
    std::ostringstream                 log;
    application::workflow::BatchRunner runner(scene, log);
    const auto                         run = [&](const std::string& steps) { return runner.run(R"({"steps": [)" + steps + "]}", dir.path()); };

    add("bar.stl", makeBox({0, 0, 0}, {160, 20, 20}));
    auto result = run(R"({"cut": {"plane": {"at": [80, 0, 0], "normal": [2, 0, 0]}, "joint": "dovetails"}},
                         {"cut": {"target": 0, "plane": {"at": [40, 0, 0], "normal": [1, 0, 0]}, "volume": [30, 30, 30]}},
                         {"assembly_guide": "guide.pdf"})");
    CHECK(result.error.empty());
    REQUIRE(result.ok);
    CHECK_THAT(log.str(), ContainsSubstring("step 1/3: cut 'bar.stl' -> 2 part(s), ") && ContainsSubstring("step 2/3: cut 'bar part 1' -> 2 part(s), "));
    CHECK_THAT(log.str(), ContainsSubstring("warning: Too large for the printer: 1, 2.") && ContainsSubstring("assembly_guide of 2 model(s)"));
    CHECK(std::filesystem::exists(dir.path() / "guide.pdf"));
    CHECK(scene.size() == 3);

    result = run(R"({"union": {"target": [0, 1]}}, {"union": {}})");
    CHECK(result.error.empty());
    REQUIRE(result.ok);
    CHECK_THAT(log.str(), ContainsSubstring("step 1/2: union of 2 model(s) -> 'bar part 2 union', 2 solid(s)"));
    CHECK_THAT(log.str(), ContainsSubstring("step 2/2: union of 2 model(s)"));
    CHECK(scene.size() == 1);

    struct Case
    {
        const char* step;
        const char* error;
    };

    const Case cases[] = {
        {R"({"cut": true})", "expected an object"},
        {R"({"cut": {}})", "\"plane\" must be an object"},
        {R"({"cut": {"plane": {"at": [0, 0, 0]}}})", "\"plane\" must be an object"},
        {R"({"cut": {"plane": {"at": [0, 0], "normal": [0, 0, 1]}}})", "\"at\" must be an array of 3 numbers"},
        {R"({"cut": {"plane": {"at": [0, 0, 0], "normal": [0, 0, 0]}}})", "\"normal\" can't be [0, 0, 0]"},
        {R"({"cut": {"plane": {"at": [0, 0, 900], "normal": [0, 0, 1]}}})", "the plane does not go through"},
        {R"({"cut": {"plane": {"at": [0, 0, 5], "normal": [0, 0, 1]}, "printer": "toaster"}})", "unknown printer"},
        {R"({"union": 3})", "expected an object"},
        {R"({"union": {}})", "at least two models"},
        {R"({"union": {"target": 0}})", "a list of model indices"},
        {R"({"union": {"target": [0, 7]}})", "no such target"},
        {R"({"union": {"target": [0, 0]}})", "the same target twice"},
        {R"({"assembly_guide": "none.pdf"})", "no model was split"},
    };
    for (const auto& [step, error] : cases)
    {
        CAPTURE(step);
        CHECK_THAT(run(step).error, ContainsSubstring(error));
    }
}
