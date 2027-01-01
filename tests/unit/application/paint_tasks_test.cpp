#include "application/service/paint.hpp"
#include "application/service/scene_geometry.hpp"
#include "application/service/scene_service.hpp"
#include "application/tasks/paint_tasks.hpp"
#include "application/tasks/scale_tasks.hpp"
#include "application/tasks/scene_editor.hpp"
#include "application/tasks/section_tasks.hpp"
#include "application/tasks/task_manager.hpp"
#include "application/tasks/union_tasks.hpp"
#include "application/workflow/batch_runner.hpp"
#include "geometry/section/mesh.hpp"
#include "support/meshes.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cstdint>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using application::service::hexOf;
using application::service::kPaintColours;
using application::service::ModelId;
using application::service::Paint;
using application::service::Rgb;
using application::service::rgbOf;
using application::service::SceneService;
using application::service::Vec3;
using application::tasks::SceneServiceEditor;
using application::tasks::TaskManager;
using application::tasks::TaskState;
using application::workflow::BatchRunner;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using geometry::occt::Transform;
using geometry::section::toShape;
using tests::support::makeBox;
namespace service = application::service;
namespace tasks   = application::tasks;

namespace
{
    constexpr Rgb kRed  = kPaintColours[3];
    constexpr Rgb kBlue = kPaintColours[7];

    struct PaintFixture
    {
        SceneService       scene;
        SceneServiceEditor editor{scene};
        TaskManager        manager;

        ModelId add(const Vec3& min, const Vec3& max, const Transform& where = {})
        {
            scene.add("box.stl", toShape(makeBox(min, max)));
            scene.setTransform(static_cast<int>(scene.size()) - 1, where);
            return scene.models().back().id;
        }

        std::string run(tasks::Task task)
        {
            const auto snapshot = manager.snapshot(manager.submit(std::move(task)));
            return snapshot && snapshot->state == TaskState::Failed ? snapshot->error : std::string();
        }

        // How much of a model each colour covers, mm2.
        [[nodiscard]] std::map<std::string, double> areas(ModelId id) const
        {
            std::map<std::string, double> areas;
            const auto*                   model = scene.find(id);
            if (model == nullptr || !model->paint)
                return areas;
            const auto mesh = geometry::section::fromShape(model->shape);
            REQUIRE(model->paint->size() == mesh.triangles.size());
            for (std::size_t i = 0; i < mesh.triangles.size(); ++i)
                if (const auto colour = model->paint->at(i))
                {
                    const auto [a, b, c] = mesh.corners(mesh.triangles[i]);
                    areas[hexOf(*colour)] += length(cross(b - a, c - a)) / 2.0;
                }
            return areas;
        }
    };
} // namespace

TEST_CASE("Colours: as text, and back", "[application][paint]")
{
    CHECK(hexOf({0x1e, 0x88, 0xe5}) == "#1E88E5");
    CHECK(rgbOf("#1e88e5") == Rgb{0x1e, 0x88, 0xe5});
    CHECK(rgbOf("FFFFFF") == Rgb{255, 255, 255});
    for (const char* text : {"", "#", "red", "#12345", "#1234567", "#12345g", "-12345"})
    {
        CAPTURE(text);
        CHECK_FALSE(rgbOf(text).has_value());
    }
}

TEST_CASE("Paint: a value, whatever was painted since", "[application][paint]")
{
    constexpr std::size_t kTriangles = 50'000; // several chunks
    const Paint           blank(kTriangles);
    CHECK(blank.isEmpty());
    CHECK(blank.size() == kTriangles);
    CHECK_FALSE(blank.at(7).has_value());

    const Paint painted = blank.with({7, 40'000}, kRed).with({8}, kBlue);
    CHECK(blank.isEmpty());
    CHECK(painted.at(7) == kRed);
    CHECK(painted.at(8) == kBlue);
    CHECK(painted.at(40'000) == kRed);
    CHECK(painted.numberAt(9) == 0);
    CHECK(painted.counts() == std::vector<std::size_t>{kTriangles - 3, 2, 1});
    CHECK(painted.with({7, 8, 40'000}, std::nullopt).isEmpty());
    CHECK(painted == blank.with({8}, kBlue).with({40'000, 7}, kRed)); // the same colours, numbered otherwise
    CHECK_FALSE(painted == blank);

    const Paint all(kTriangles, kBlue);
    CHECK(all.counts() == std::vector<std::size_t>{0, kTriangles});

    // Pieces have the colour of what they are pieces of; past the end, none.
    const Paint grown = painted.grown({7, 9, 8});
    CHECK(grown.size() == kTriangles + 3);
    CHECK(grown.at(kTriangles) == kRed);
    CHECK_FALSE(grown.at(kTriangles + 1).has_value());
    CHECK(grown.at(kTriangles + 2) == kBlue);
    CHECK(grown.counts() == std::vector<std::size_t>{kTriangles - 2, 3, 2});

    const Paint after = painted.following({8, 9, 7, 0xffff'ffffU});
    CHECK(after.at(0) == kBlue);
    CHECK_FALSE(after.at(1).has_value());
    CHECK(after.at(2) == kRed);
    CHECK_FALSE(after.at(3).has_value());

    CHECK(painted.over(all).at(7) == kRed);
    CHECK(painted.over(all).at(9) == kBlue);
    CHECK(blank.over(painted) == painted);
}

TEST_CASE("Paint: past 255 colours, the nearest there is", "[application][paint]")
{
    Paint paint(300);
    for (std::uint32_t i = 0; i < 300; ++i)
        paint = paint.with({i}, Rgb{static_cast<std::uint8_t>(i % 256), static_cast<std::uint8_t>(i / 256 * 100), 0});
    CHECK(paint.colours().size() == Paint::kMostColours);
    CHECK(paint.at(10) == Rgb{10, 0, 0});
    CHECK(paint.at(299).has_value());
}

TEST_CASE_METHOD(PaintFixture, "Painting tasks: whole, up to the edges, and under a brush", "[application][paint]")
{
    const auto id    = add({0, 0, 0}, {40, 30, 20});
    const auto index = service::buildPickIndex(scene.find(id)->shape);

    REQUIRE(run(tasks::fillTask(scene, editor, id, std::nullopt, kBlue)).empty());
    CHECK(areas(id)[hexOf(kBlue)] == Approx(2.0 * (1200 + 800 + 600)));

    const auto top = index->closest({5, 5, 20}, {0, 0, 1}, 0.1);
    REQUIRE(top.has_value());
    REQUIRE(run(tasks::fillTask(scene, editor, id, *top, kRed)).empty());
    CHECK(areas(id)[hexOf(kRed)] == Approx(1200.0));

    const auto stroke = std::make_shared<service::Stroke>(scene.find(id)->shape, index, 5.0);
    stroke->dab({20, 15, 20}, {0, 0, 1});
    REQUIRE(run(tasks::strokeTask(scene, editor, id, stroke, kBlue)).empty());
    const double disc = std::numbers::pi * 25.0;
    CHECK(areas(id)[hexOf(kRed)] == Approx(1200.0 - disc).epsilon(0.02));
    CHECK(scene.find(id)->shape.triangleCount() > 12); // cut to be round

    // Nothing comes of a stroke over what the model was before.
    const auto before = scene.find(id)->paint;
    REQUIRE(run(tasks::strokeTask(scene, editor, id, stroke, kRed)).empty());
    CHECK(scene.find(id)->paint == before);

    REQUIRE(run(tasks::fillTask(scene, editor, id, std::nullopt, std::nullopt)).empty());
    CHECK(scene.find(id)->paint == nullptr);
    CHECK_FALSE(run(tasks::fillTask(scene, editor, ModelId{99}, std::nullopt, kRed)).empty());
}

TEST_CASE_METHOD(PaintFixture, "Paint stays on models that are scaled, split and united", "[application][paint][section]")
{
    // The top of a beam, turned on its side and away from the origin.
    const auto id  = add({0, 0, 0}, {300, 40, 30}, {.moveX = 50, .moveY = -20, .moveZ = 7, .rotateX = 90});
    const auto top = service::buildPickIndex(scene.find(id)->shape)->closest({5, 5, 30}, {0, 0, 1}, 0.1);
    REQUIRE(run(tasks::fillTask(scene, editor, id, top, kRed)).empty());
    REQUIRE(run(tasks::scaleTask(scene, editor, {id}, {1, 2, 1})).empty());
    CHECK(areas(id)[hexOf(kRed)] == Approx(300.0 * 40.0));

    std::vector<ModelId> parts;
    REQUIRE(run(tasks::sectionTask(scene, editor, id, {.volume = {.width = 120, .depth = 120, .height = 120}},
                                   [&](const tasks::SectionReport& report) { parts = report.models; }))
                .empty());
    REQUIRE(parts.size() >= 3);
    const auto painted = [&] { return std::accumulate(parts.begin(), parts.end(), 0.0, [&](double sum, ModelId part) { return sum + areas(part)[hexOf(kRed)]; }); };
    CHECK(painted() == Approx(300.0 * 40.0).epsilon(0.01)); // all of it, and none on the cuts

    const auto             other = add({0, 0, 0}, {10, 10, 10}, {.moveX = 1000});
    std::vector<ModelId>   few{parts.front(), other};
    const double           before = areas(parts.front())[hexOf(kRed)];
    std::optional<ModelId> united;
    REQUIRE(run(tasks::unionTask(scene, editor, few, [&](const tasks::UnionReport& report) { united = report.model; })).empty());
    REQUIRE(united.has_value());
    CHECK(areas(*united)[hexOf(kRed)] == Approx(before).epsilon(0.01));
}

TEST_CASE_METHOD(PaintFixture, "What a cut makes of a model painted all over is painted too", "[application][paint][section]")
{
    const auto id = add({0, 0, 0}, {300, 40, 30});
    REQUIRE(run(tasks::fillTask(scene, editor, id, std::nullopt, kBlue)).empty());
    std::vector<ModelId> parts;
    REQUIRE(run(tasks::sectionTask(scene, editor, id, {.volume = {.width = 200, .depth = 200, .height = 200}},
                                   [&](const tasks::SectionReport& report) { parts = report.models; }))
                .empty());
    REQUIRE(parts.size() == 2);
    for (const auto part : parts)
    {
        REQUIRE(scene.find(part)->paint != nullptr);
        CHECK(scene.find(part)->paint->overall() == kBlue);
    }
}

TEST_CASE("BatchRunner: paint", "[application][batch][paint]")
{
    SceneService       scene;
    std::ostringstream log;
    BatchRunner        runner{scene, log};
    scene.add("box.stl", toShape(makeBox({0, 0, 0}, {40, 30, 20})));
    const auto paint = [&](const std::string& step) { return runner.run(R"({"steps": [{"paint": )" + step + "}]}", ".").error; };
    CHECK(paint(R"({"colour": "#E53935"})").empty());
    CHECK(scene.models()[0].paint->counts() == std::vector<std::size_t>{0, 12});
    CHECK(paint(R"({"colour": "#1E88E5", "reach": "face", "at": [5, 5, 20]})").empty());
    CHECK(scene.models()[0].paint->counts() == std::vector<std::size_t>{0, 10, 2});
    CHECK(paint(R"({"colour": "#43A047", "reach": "brush", "at": [20, 15, 20], "diameter": 6})").empty());
    CHECK(scene.models()[0].paint->counts().size() == 4);
    CHECK(paint(R"({"colour": "none"})").empty());
    CHECK(scene.models()[0].paint == nullptr);
    CHECK_THAT(log.str(), ContainsSubstring("paint all (face) #1E88E5") && ContainsSubstring("paint all (model) none"));

    CHECK_THAT(paint("{}"), ContainsSubstring("\"colour\" must be"));
    CHECK_THAT(paint(R"({"colour": "red"})"), ContainsSubstring("\"colour\" must be"));
    CHECK_THAT(paint(R"({"colour": "none", "reach": "face"})"), ContainsSubstring("\"at\" is needed"));
    CHECK_THAT(paint(R"({"colour": "none", "reach": "face", "at": [0, 0, 90]})"), ContainsSubstring("is not within 1 mm"));
    CHECK_THAT(paint(R"({"colour": "none", "reach": "spray"})"), ContainsSubstring("\"reach\" must be"));
}
