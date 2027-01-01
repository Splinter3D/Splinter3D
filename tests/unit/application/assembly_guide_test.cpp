#include "application/service/assembly_guide.hpp"
#include "application/tasks/guide_tasks.hpp"
#include "application/tasks/scene_editor.hpp"
#include "application/tasks/section_tasks.hpp"
#include "application/tasks/task_manager.hpp"
#include "application/workflow/batch_runner.hpp"
#include "geometry/section/sectioning.hpp"
#include "support/meshes.hpp"
#include "support/pdf.hpp"
#include "support/temp_dir.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using application::service::assemblyGuide;
using application::service::AssemblyPlan;
using application::service::BuildVolume;
using application::service::GuideTexts;
using application::service::looseCounts;
using application::service::SceneService;
using application::service::sizeOf;
using application::tasks::SceneServiceEditor;
using application::tasks::SectionLayout;
using application::tasks::SectionOptions;
using application::tasks::SectionReport;
using application::tasks::TaskManager;
using application::tasks::TaskState;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using geometry::section::LooseItem;
using geometry::section::LoosePiece;
using geometry::section::toShape;
using tests::support::makeBox;
using tests::support::Pdf;
namespace tasks = application::tasks;

namespace
{
    const BuildVolume kPrinter{.width = 220, .depth = 220, .height = 250};

    struct GuideFixture
    {
        SceneService            scene;
        SceneServiceEditor      editor{scene};
        TaskManager             manager;
        tests::support::TempDir tmp;

        SectionReport split(const geometry::section::Mesh& mesh, const SectionOptions& options, const std::string& name = "beam.stl")
        {
            scene.add(name, toShape(mesh));
            std::optional<SectionReport> report;
            manager.submit(tasks::sectionTask(scene, editor, scene.models().back().id, options, [&](const SectionReport& result) { report = result; }));
            REQUIRE(report);
            return *report;
        }

        static std::string read(const std::filesystem::path& file)
        {
            std::ifstream in(file, std::ios::binary);
            return {std::istreambuf_iterator<char>(in), {}};
        }
    };
} // namespace

TEST_CASE("Assembly guide: loose pieces are counted by size", "[application][guide]")
{
    const LoosePiece       dowel{.kind = LoosePiece::Kind::Dowel, .diameter = 6, .length = 15, .square = false};
    const LoosePiece       thick{.kind = LoosePiece::Kind::Dowel, .diameter = 12, .length = 30, .square = false};
    const LoosePiece       magnet{.kind = LoosePiece::Kind::Magnet, .diameter = 8, .length = 2.5, .square = false};
    std::vector<LooseItem> items(4);
    items[0].piece    = magnet;
    items[1].piece    = dowel;
    items[2].piece    = thick;
    items[3].piece    = dowel;
    const auto counts = looseCounts(items);
    REQUIRE(counts.size() == 3);
    CHECK(counts[0] == std::pair{thick, std::size_t{1}});
    CHECK(counts[1] == std::pair{dowel, std::size_t{2}});
    CHECK(counts[2] == std::pair{magnet, std::size_t{2}}); // one on each side
    CHECK(sizeOf(dowel) == "6 \u00d7 15");
    CHECK(sizeOf(magnet) == "8 \u00d7 2.5");
}

TEST_CASE_METHOD(GuideFixture, "Section task: dowels are models too, on the plates or in place", "[application][tasks][section]")
{
    const auto mesh = makeBox({0, 0, 0}, {400, 100, 80});
    for (const auto layout : {SectionLayout::Plates, SectionLayout::Assembled})
    {
        scene.clear();
        const auto report = split(mesh, {.volume = kPrinter, .joint = "dowels", .layout = layout});
        CHECK(report.models.size() == 2);
        REQUIRE_FALSE(report.dowels.empty());
        CHECK(report.all().size() == report.models.size() + report.dowels.size());
        REQUIRE(report.pieces.size() == 1);
        CHECK_THAT(report.pieces[0], ContainsSubstring(std::to_string(report.joints) + " dowel(s) of 12 \u00d7 30 mm"));
        CHECK_THAT(scene.names().back(), ContainsSubstring("beam dowels"));

        geometry::section::Box3 box;
        double                  volume = 0.0;
        for (const auto id : report.dowels)
        {
            const auto* model = scene.find(id);
            REQUIRE(model != nullptr);
            const auto one   = geometry::section::fromShape(model->shape);
            const auto place = geometry::section::fromTransform(model->transform);
            CHECK(geometry::section::isClosed(one));
            volume += geometry::section::volumeOf(one);
            for (const auto& p : one.vertices)
                box.add(place(p));
        }
        CHECK(volume > 0.0);
        if (layout == SectionLayout::Plates)
            CHECK(box.min.z == Approx(0.0).margin(1e-3));
        else // across the cut
        {
            CHECK(box.min.x == Approx(185.0).margin(16.0));
            CHECK(box.size().x == Approx(30.0).margin(1e-3));
        }
    }
    const auto bought = split(mesh, {.volume = kPrinter, .joint = "magnets"}, "other");
    CHECK(bought.dowels.empty());
    REQUIRE(bought.pieces.size() == 1);
    CHECK_THAT(bought.pieces[0], ContainsSubstring(std::to_string(2 * bought.joints) + " magnets"));
}

TEST_CASE_METHOD(GuideFixture, "Assembly guide: a cover, plates, parts, then a step for each cut", "[application][guide]")
{
    const auto report = split(makeBox({0, 0, 0}, {400, 300, 60}), {.volume = kPrinter, .joint = "dovetails"}, "Caf\u00e9 (1).stl");
    REQUIRE(report.assembly);
    CHECK(report.assembly->name == "Caf\u00e9 (1)");
    CHECK(report.assembly->parts.size() == 4);

    std::vector<double>        progress;
    geometry::section::Monitor monitor;
    monitor.progress       = [&](double fraction) { progress.push_back(fraction); };
    const std::string file = assemblyGuide(std::vector{report.assembly}, GuideTexts(), monitor);
    const Pdf         pdf(file);
    CHECK(pdf.pagesWith("(Caf\xe9 \\(1\\)) Tj") == 1);
    CHECK(pdf.pagesWith("(Assembly guide) Tj") == 1);
    CHECK(pdf.pagesWith("(Parts: 4) Tj") == 1);
    CHECK(pdf.pagesWith("(Steps: 3) Tj") == 1);
    CHECK(pdf.pagesWith("(Plates to print) Tj") >= 1);
    CHECK(pdf.pagesWith("(Parts) Tj") == 1);
    CHECK(pdf.pagesWith("(Fit \\(1\\), then slide until it stops \\(2\\).) Tj") == 2); // two small steps on a page, then the last one
    CHECK(pdf.pagesWith("(Step 2) Tj") == 1);
    CHECK(progress.back() == Approx(1.0));
    CHECK(std::ranges::is_sorted(progress));
    CHECK(assemblyGuide(std::vector{report.assembly}, GuideTexts()) == file); // the same whenever it is made

    SECTION("several models in one guide, whatever the joints and the layout")
    {
        std::vector plans{report.assembly};
        for (const char* joint : {"pegs", "tenons", "dowels", "magnets", ""})
            plans.push_back(split(makeBox({0, 0, 0}, {400, 60, 60}), {.volume = kPrinter, .joint = joint, .layout = SectionLayout::Assembled}, "bar").assembly);
        const Pdf all(assemblyGuide(plans, GuideTexts()));
        CHECK(all.pagesWith("(bar) Tj") == 5);
        CHECK(all.pagesWith("(Plates to print) Tj") == pdf.pagesWith("(Plates to print) Tj")); // only of the first
        CHECK(all.pagesWith("(No joint here: glue the faces.) Tj") == 1);
        CHECK(all.pagesWith("(to buy) Tj") == 1);
        CHECK(all.pagesWith("(printed) Tj") == 1);
    }
    SECTION("it stops when asked to")
    {
        geometry::section::Monitor stopped;
        stopped.cancelled = [] { return true; };
        CHECK_THROWS_AS(assemblyGuide(std::vector{report.assembly}, GuideTexts(), stopped), geometry::section::Cancelled);
    }
}

TEST_CASE_METHOD(GuideFixture, "Assembly guide task: writes the file, even once the parts are gone", "[application][tasks][guide]")
{
    const auto report = split(makeBox({0, 0, 0}, {400, 100, 80}), {.volume = kPrinter});
    scene.clear();
    const auto file = tmp.path() / "new folder" / "guide.pdf";
    auto       task = tasks::assemblyGuideTask({report.assembly}, file);
    CHECK(task.name == "Write guide.pdf");
    CHECK(task.reads.empty());
    CHECK(task.writes.empty());
    const auto done = manager.snapshot(manager.submit(std::move(task)));
    CHECK((!done || done->state != TaskState::Failed));
    CHECK(Pdf(read(file)).drawings.size() == 4);
    CHECK_FALSE(tests::support::hasTemporaryFiles(file.parent_path()));

    CHECK_THROWS_AS(tasks::assemblyGuideTask({}, file), std::invalid_argument);

    // A folder is in the way.
    const auto failed = manager.snapshot(manager.submit(tasks::assemblyGuideTask({report.assembly}, tmp.path() / "new folder")));
    REQUIRE(failed);
    CHECK(failed->state == TaskState::Failed);
    CHECK_THAT(failed->error, ContainsSubstring("new folder"));
    CHECK_FALSE(tests::support::hasTemporaryFiles(tmp.path()));
}

TEST_CASE_METHOD(GuideFixture, "Batch: writes the guide of the models split before", "[application][workflow][guide]")
{
    scene.add("beam", toShape(makeBox({0, 0, 0}, {400, 100, 80})));
    std::ostringstream                 log;
    application::workflow::BatchRunner runner(scene, log);
    const auto                         result = runner.run(R"({"steps": [
        {"section": {"volume": [220, 220, 250], "joint": "magnets"}},
        {"assembly_guide": "out/guide.pdf"},
        {"clear": true},
        {"assembly_guide": "out/none.pdf"}]})",
                                                           tmp.path());
    CHECK_FALSE(result.ok);
    CHECK(result.stepsRun == 3);
    CHECK_THAT(result.error, ContainsSubstring("step 4/4 (assembly_guide): no model was split"));
    CHECK_THAT(log.str(), ContainsSubstring("magnets of 12 \u00d7 3 mm, to buy") && ContainsSubstring("assembly_guide of 1 model(s) to"));
    CHECK(Pdf(read(tmp.path() / "out" / "guide.pdf")).pagesWith("(to buy) Tj") == 1);
}
