#include "application/tasks/scene_editor.hpp"
#include "application/tasks/section_tasks.hpp"
#include "application/tasks/task_manager.hpp"
#include "application/workflow/batch_runner.hpp"
#include "geometry/section/sectioning.hpp"
#include "support/manual_poster.hpp"
#include "support/meshes.hpp"
#include "support/temp_dir.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <filesystem>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using application::service::BuildVolume;
using application::service::SceneService;
using application::tasks::SceneServiceEditor;
using application::tasks::SectionLayout;
using application::tasks::SectionOptions;
using application::tasks::SectionReport;
using application::tasks::TaskManager;
using application::tasks::TaskState;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using geometry::occt::Shape;
using geometry::occt::Transform;
using geometry::section::Box3;
using geometry::section::toShape;
using tests::support::combine;
using tests::support::insideOut;
using tests::support::makeBox;
using tests::support::makeSphere;
namespace tasks = application::tasks;

namespace
{
    const BuildVolume kPrinter{.width = 220, .depth = 220, .height = 250};

    struct SectionFixture
    {
        SceneService                 scene;
        SceneServiceEditor           editor{scene};
        TaskManager                  manager;
        std::optional<SectionReport> report;

        std::string split(application::service::ModelId id, const SectionOptions& options)
        {
            report.reset();
            const auto task     = manager.submit(tasks::sectionTask(scene, editor, id, options, [this](const SectionReport& result) { report = result; }));
            const auto snapshot = manager.snapshot(task);
            return snapshot && snapshot->state == TaskState::Failed ? snapshot->error : std::string();
        }

        // Where a model is in the scene.
        static Box3 boxOf(const SceneService::Model& model)
        {
            const auto placement = geometry::section::fromTransform(model.transform);
            Box3       box;
            for (const auto& p : geometry::section::fromShape(model.shape).vertices)
                box.add(placement(p));
            return box;
        }

        static double volumeOf(const SceneService::Model& model)
        {
            return geometry::section::volumeOf(geometry::section::fromShape(model.shape));
        }
    };
} // namespace

TEST_CASE_METHOD(SectionFixture, "Section task: replaces the model with parts laid on plates", "[application][tasks][section]")
{
    scene.add("other.stl", toShape(makeBox({0, 0, 0}, {10, 10, 10})));
    scene.add("beam.stl", toShape(makeBox({0, 0, 0}, {600, 100, 100})));
    const auto id   = scene.models()[1].id;
    const auto task = tasks::sectionTask(scene, editor, id, {.volume = kPrinter});
    CHECK(task.name == "Split beam.stl");
    CHECK(task.writes == std::vector{id});

    REQUIRE(split(id, {.volume = kPrinter}).empty());
    REQUIRE(report);
    CHECK(report->name == "beam.stl");
    CHECK(report->models.size() == 3);
    CHECK(report->cuts == 2);
    CHECK(report->joints >= 4);
    CHECK(report->warnings.empty());

    CHECK(scene.names() == std::vector<std::string>{"other.stl", "beam part 1", "beam part 2", "beam part 3"});
    CHECK(scene.find(id) == nullptr);
    double volume = 0.0;
    for (const auto part : report->models)
    {
        const auto* model = scene.find(part);
        REQUIRE(model != nullptr);
        volume += volumeOf(*model);
        const auto box = boxOf(*model);
        CHECK(box.min.z == Approx(0.0).margin(1e-3));
        CHECK(box.size().x <= 216.0 + 1e-3);
        CHECK(box.size().y <= 216.0 + 1e-3);
        CHECK(box.size().z <= 248.0 + 1e-3);
        for (const auto other : report->models)
            if (other != part)
                CHECK_FALSE(box.overlaps(boxOf(*scene.find(other))));
    }
    CHECK(volume == Approx(600.0 * 100.0 * 100.0).epsilon(0.01));
}

TEST_CASE_METHOD(SectionFixture, "Section task: parts can stay where they are in the model", "[application][tasks][section]")
{
    // Turned, so it needs its placement to be right.
    scene.add("beam.stl", toShape(makeBox({0, 0, 0}, {400, 100, 80})));
    scene.setTransform(0, Transform{.moveX = 30, .moveY = -20, .moveZ = 7, .rotateZ = 90});
    const auto before = boxOf(scene.models()[0]);

    REQUIRE(split(scene.models()[0].id, {.volume = kPrinter, .layout = SectionLayout::Assembled}).empty());
    REQUIRE(scene.size() == 2);
    Box3 after;
    for (const auto& model : scene.models())
        after.add(boxOf(model));
    CHECK(length(after.min - before.min) < 1e-3);
    CHECK(length(after.max - before.max) < 1e-3);
}

TEST_CASE_METHOD(SectionFixture, "Section task: a model that fits is kept, and laid on the bed", "[application][tasks][section]")
{
    // A slab standing on its edge, away from its origin.
    scene.add("slab.stl", toShape(makeBox({50, 60, 70}, {150, 65, 170})));
    scene.setTransform(0, Transform{.moveX = 5, .rotateX = 20});
    const auto id = scene.models()[0].id;

    SECTION("laid flat")
    {
        REQUIRE(split(id, {.volume = kPrinter}).empty());
        REQUIRE(scene.size() == 1);
        CHECK(scene.models()[0].id == id);
        CHECK(scene.models()[0].name == "slab.stl");
        CHECK(report->models == std::vector{id});
        CHECK(report->cuts == 0);
        const auto box = boxOf(scene.models()[0]);
        CHECK(box.min.z == Approx(0.0).margin(1e-3));
        CHECK(box.max.z == Approx(5.0).margin(1e-3));
    }
    SECTION("left alone if parts are to stay in place")
    {
        const auto before = scene.transform(0);
        REQUIRE(split(id, {.volume = kPrinter, .layout = SectionLayout::Assembled}).empty());
        CHECK(scene.transform(0) == before);
    }
}

TEST_CASE_METHOD(SectionFixture, "Section task: keeps the mesh precision", "[application][tasks][section]")
{
    scene.add("beam", toShape(makeBox({0, 0, 0}, {400, 100, 80}), Shape::Precision::Double));
    REQUIRE(split(scene.models()[0].id, {.volume = kPrinter}).empty());
    for (const auto& model : scene.models())
        CHECK(model.shape.precision() == Shape::Precision::Double);
}

TEST_CASE_METHOD(SectionFixture, "Section task: tells what to know before printing", "[application][tasks][section]")
{
    scene.add("box", toShape(combine({makeBox({0, 0, 0}, {150, 150, 400}), insideOut(makeBox({2, 2, 2}, {148, 148, 398}))})));
    REQUIRE(split(scene.models()[0].id, {.volume = kPrinter}).empty());
    CHECK(report->joints == 0);
    REQUIRE(report->warnings.size() == 1);
    CHECK_THAT(report->warnings[0], ContainsSubstring("Too thin for joints") && ContainsSubstring("1\u20132"));

    // A long list is cut short, and says by how much.
    const auto rod = scene.add("rod", toShape(makeBox({0, 0, 0}, {3000, 4, 4})));
    REQUIRE(split(scene.models()[rod].id, {.volume = kPrinter}).empty());
    REQUIRE(report->warnings.size() == 1);
    CHECK_THAT(report->warnings[0], ContainsSubstring("(+" + std::to_string(report->models.size() - 1 - 6) + ")"));
}

TEST_CASE_METHOD(SectionFixture, "Section task: failures leave the scene as it was", "[application][tasks][section]")
{
    scene.add("beam", toShape(makeBox({0, 0, 0}, {400, 100, 80})));
    const auto id = scene.models()[0].id;
    CHECK(split(id, {.volume = {.width = 3, .depth = 3, .height = 3}}) == "the printer is too small to split this model for it");
    CHECK_FALSE(report);
    CHECK(scene.names() == std::vector<std::string>{"beam"});

    CHECK_THROWS_AS(tasks::sectionTask(scene, editor, id, {.volume = kPrinter, .joint = "nails"}), std::invalid_argument);

    auto late = tasks::sectionTask(scene, editor, id, {.volume = kPrinter});
    scene.clear();
    const auto snapshot = manager.snapshot(manager.submit(std::move(late)));
    REQUIRE(snapshot);
    CHECK(snapshot->error == "model \"beam\" no longer exists");
}

TEST_CASE("Section task: runs in the background, tells its progress and can be cancelled", "[application][tasks][section]")
{
    tests::support::ManualPoster ui;
    SceneService                 scene;
    SceneServiceEditor           editor(scene);
    TaskManager                  manager(ui.poster());
    scene.add("ball", toShape(makeSphere({0, 0, 0}, 300, 5)));
    const auto id = scene.models()[0].id;

    std::vector<double> progress;
    manager.setListener([&](const tasks::TaskSnapshot& task, bool /*removed*/) {
        if (task.progress)
            progress.push_back(*task.progress);
    });

    manager.cancel(manager.submit(tasks::sectionTask(scene, editor, id, {.volume = kPrinter})));
    REQUIRE(ui.drainUntil([&] { return manager.idle(); }));
    CHECK(scene.names() == std::vector<std::string>{"ball"}); // untouched

    manager.submit(tasks::sectionTask(scene, editor, id, {.volume = kPrinter}));
    CHECK(scene.size() == 1); // not on this thread
    REQUIRE(ui.drainUntil([&] { return manager.idle(); }));
    CHECK(scene.size() > 8);
    CHECK_FALSE(progress.empty());
    CHECK(std::ranges::is_sorted(progress));
}

TEST_CASE_METHOD(SectionFixture, "Section task: each part goes to its own file", "[application][tasks][section]")
{
    const tests::support::TempDir dir;
    const auto                    folder = dir.path() / "parts" / "of it"; // created
    const auto                    cube   = toShape(makeBox({0, 0, 0}, {10, 10, 10}));
    scene.add("a/b: c?.stl", cube);
    scene.add("Beam part 1", cube);
    scene.add("beam part 1", cube);
    scene.add("nul.stl", cube);
    scene.add("...", cube);
    scene.setTransform(1, Transform{.moveX = 100});

    const auto files = tasks::partFiles(scene, scene.ids(), folder);
    REQUIRE(files.size() == 5);
    CHECK(files[0] == folder / "a_b_ c_.stl");
    CHECK(files[1] == folder / "Beam part 1.stl");
    CHECK(files[2] == folder / "beam part 1 (2).stl");
    CHECK(files[3] == folder / "_nul.stl");
    CHECK(files[4] == folder / "_.stl");

    const auto task = tasks::exportPartsTask(scene, scene.ids(), folder);
    CHECK(task.name == "Export 5 part(s)");
    manager.submit(task);
    for (const auto& file : files)
        CHECK(std::filesystem::exists(file));
    CHECK_FALSE(tests::support::hasTemporaryFiles(folder));
    CHECK(geometry::section::bounds(geometry::section::fromShape(Shape::fromSTL(files[1]))).min.x == Approx(100.0)); // where it is in the scene

    CHECK(manager.snapshot(manager.submit(tasks::exportPartsTask(scene, {}, folder)))->error == "no model loaded");
}

TEST_CASE_METHOD(SectionFixture, "Section batch step: splits and exports", "[application][batch][section]")
{
    const tests::support::TempDir      dir;
    std::ostringstream                 log;
    const auto                         printers = application::service::PrinterCatalog::load(std::filesystem::path(SPLINTER3D_TEST_ASSETS_DIR) / "printers" / "catalog.json");
    application::workflow::BatchRunner runner(scene, log, printers);
    const auto                         run = [&](const std::string& step) { return runner.run(R"({"steps": [)" + step + "]}", dir.path()); };

    scene.add("beam.stl", toShape(makeBox({0, 0, 0}, {400, 100, 80})));
    scene.add("cube.stl", toShape(makeBox({0, 0, 0}, {10, 10, 10})));
    const auto result = run(R"({"section": {"target": 0, "printer": "prusa-mk4s"}}, {"export_parts": "parts"})");
    CHECK(result.error.empty());
    REQUIRE(result.ok);
    CHECK_THAT(log.str(), ContainsSubstring("step 1/2: section 'beam.stl' -> 2 part(s), 1 cut(s), "));
    CHECK_THAT(log.str(), ContainsSubstring("step 2/2: export_parts 3 file(s) to "));
    for (const char* file : {"cube.stl", "beam part 1.stl", "beam part 2.stl"})
        CHECK(std::filesystem::exists(dir.path() / "parts" / file));

    // Every option at once.
    REQUIRE(run(R"({"section": {"volume": [60, 60, 200], "bed": "round", "joint": "none", "clearance": 0.3, "margin": 0, "orient": false, "layout": "assembled"}})").ok);
    CHECK(scene.size() > 3);

    struct Case
    {
        const char* step;
        const char* error;
    };

    const Case cases[] = {
        {R"({"section": true})", "expected an object"},
        {R"({"section": {}})", "either \"printer\" or \"volume\" is needed"},
        {R"({"section": {"printer": "prusa-mk4s", "volume": [1, 2, 3]}})", "either \"printer\" or \"volume\" is needed"},
        {R"({"section": {"printer": "toaster"}})", "unknown printer \"toaster\""},
        {R"({"section": {"volume": [1, 2]}})", "\"volume\" must be an array of 3 numbers"},
        {R"({"section": {"volume": [100, 0, 100]}})", "\"volume\" must be positive"},
        {R"({"section": {"volume": [100, 90, 100], "bed": "round"}})", "[diameter, diameter, height]"},
        {R"({"section": {"volume": [100, 90, 100], "bed": "oval"}})", "\"bed\" must be \"rectangular\" or \"round\""},
        {R"({"section": {"volume": [100, 90, 100], "joint": "nails"}})", "\"joint\" must be \"pegs\""},
        {R"({"section": {"volume": [100, 90, 100], "clearance": -1}})", "\"clearance\" must be a number of millimeters"},
        {R"({"section": {"volume": [100, 90, 100], "orient": 1}})", "\"orient\" must be true or false"},
        {R"({"section": {"volume": [100, 90, 100], "layout": "pile"}})", "\"layout\" must be \"plates\" or \"assembled\""},
        {R"({"section": {"volume": [100, 90, 100], "target": 99}})", "no such target"},
        {R"({"section": {"volume": [3, 3, 3], "target": 0}})", "the printer is too small"},
        {R"({"export_parts": 3})", "expected a non-empty path string"},
    };
    for (const auto& [step, error] : cases)
    {
        CAPTURE(step);
        CHECK_THAT(run(step).error, ContainsSubstring(error));
    }
    scene.clear();
    CHECK_THAT(run(R"({"export_parts": "parts"})").error, ContainsSubstring("(no model loaded)"));
}
