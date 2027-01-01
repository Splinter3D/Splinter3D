#include "application/service/layer_preview.hpp"
#include "application/service/printer_catalog.hpp"
#include "application/tasks/print_tasks.hpp"
#include "application/tasks/task_manager.hpp"
#include "geometry/section/mesh.hpp"
#include "support/meshes.hpp"
#include "support/temp_dir.hpp"

#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

using application::service::GcodeObstacle;
using application::service::LineKind;
using application::service::LineMesh;
using application::service::LineVertex;
using application::service::ModelId;
using application::service::Printer;
using application::service::PrinterTechnology;
using application::service::PrintSettings;
using application::service::SceneService;
using application::service::SlicedPrint;
using application::service::Slicer;
using application::service::Vec3;
using application::tasks::PrintReport;
using application::tasks::TaskManager;
using Catch::Approx;
using geometry::slicing::Layer;
using geometry::slicing::ToolPath;

namespace
{
    Vec3 pointOf(const LineVertex& vertex)
    {
        return {static_cast<double>(vertex.at[0]), static_cast<double>(vertex.at[1]), static_cast<double>(vertex.at[2])};
    }

    // Whether light falls on the outside of every triangle: its corners go round as their normals say.
    bool isOutside(const LineMesh& mesh)
    {
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
        {
            const auto& a      = mesh.vertices.at(mesh.indices[i]);
            const auto& b      = mesh.vertices.at(mesh.indices[i + 1]);
            const auto& c      = mesh.vertices.at(mesh.indices[i + 2]);
            const Vec3  normal = cross(pointOf(b) - pointOf(a), pointOf(c) - pointOf(a));
            if (normal.z < -1e-6)
                return false;
        }
        return true;
    }

    Layer layerOf(std::vector<ToolPath> paths, double top = 0.4)
    {
        Layer layer;
        layer.top   = top;
        layer.paths = std::move(paths);
        return layer;
    }

    ToolPath ringOf(double radius, int sides)
    {
        ToolPath ring{{}, LineKind::OuterWall, true, 0.5};
        for (int i = 0; i < sides; ++i)
            ring.points.push_back({radius * std::cos(2.0 * std::numbers::pi * i / sides), radius * std::sin(2.0 * std::numbers::pi * i / sides)});
        return ring;
    }

    ModelId addBox(SceneService& scene, const Vec3& from, const Vec3& to)
    {
        const std::size_t index = scene.add("box.stl", geometry::section::toShape(tests::support::makeBox(from, to)));
        return scene.models()[index].id;
    }

    PrintSettings slicedHere()
    {
        PrintSettings settings;
        settings.slicer = Slicer::Splinter3D;
        return settings;
    }
} // namespace

TEST_CASE("meshOf: a line is as wide and as high as its plastic", "[unit][application][layers]")
{
    const LineMesh mesh = application::service::meshOf(layerOf({{{{10, 5}, {30, 5}}, LineKind::Infill, false, 0.5}}), 0.2, 0.01);
    CHECK(mesh.box.min.y == Approx(4.75));
    CHECK(mesh.box.max.y == Approx(5.25));
    CHECK(mesh.box.min.x == Approx(9.75)); // the plastic goes on around its ends
    CHECK(mesh.box.max.x == Approx(30.25));
    CHECK(mesh.box.min.z == Approx(0.2));
    CHECK(mesh.box.max.z == Approx(0.4));
    CHECK(mesh.indices.size() == 3U * 6U); // two sides, and both ends
    CHECK(isOutside(mesh));
}

TEST_CASE("meshOf: a closed line has no end, and corners are as wide as the rest", "[unit][application][layers]")
{
    const LineMesh mesh = application::service::meshOf(layerOf({{{{0, 0}, {20, 0}, {20, 10}, {0, 10}}, LineKind::OuterWall, true, 0.5}}), 0.2, 0.01);
    CHECK(mesh.box.min.x == Approx(-0.25));
    CHECK(mesh.box.max.y == Approx(10.25));
    CHECK(mesh.indices.size() == 4U * 4U * 3U);
    CHECK(isOutside(mesh));
}

TEST_CASE("meshOf: leaves out what no one would see, and more if it is too much", "[unit][application][layers]")
{
    const auto  fine   = ringOf(20.0, 2000);
    const auto  round  = application::service::meshOf(layerOf({fine}), 0.2, 0.01);
    std::size_t points = round.vertices.size() / 4;
    CHECK(points < 400);
    CHECK(points > 40); // still round
    CHECK(round.box.max.x == Approx(20.25).margin(0.02));

    const std::vector<Layer> layers(50, layerOf({fine}));
    const auto               light = application::service::meshesOf(layers, 0, 0.2, 1000, {}).front();
    CHECK(light.vertices.size() / 4 <= 1000);
    CHECK(light.vertices.size() / 4 >= 200);
    const auto all = application::service::meshesOf(layers, 0, 0.2, 1'000'000, {}).front();
    CHECK(all.vertices.size() > light.vertices.size());
    CHECK(all.indices.size() % 3 == 0);
    for (const auto index : all.indices)
        REQUIRE(index < all.vertices.size());
}

TEST_CASE("meshesOf: each model has its own lines", "[unit][application][layers]")
{
    ToolPath one{{{0, 0}, {10, 0}}, LineKind::Infill, false, 0.5};
    ToolPath other{{{50, 0}, {60, 0}}, LineKind::Infill, false, 0.5};
    ToolPath both{{{-5, -5}, {65, -5}}, LineKind::Skirt, false, 0.5};
    one.model   = 0;
    other.model = 1;
    const std::vector<Layer> layers{layerOf({one, other, both}), layerOf({one}, 0.6)};
    const auto               looks = application::service::meshesOf(layers, 2, 0.2, 1'000'000, {});
    REQUIRE(looks.size() == 3);
    CHECK(looks[0].box.max.x < 11.0);
    CHECK(looks[0].box.max.z == Approx(0.6));
    CHECK(looks[1].box.min.x > 49.0);
    CHECK(looks[1].box.max.z == Approx(0.4));
    CHECK(looks[2].box.min.x < -4.0);

    CHECK(application::service::meshOf(layers[0], 0.2, 0.01).vertices.size() == 24);
    CHECK(application::service::meshOf(layers[0], 0.2, 0.01, {1}).box.min.x > 49.0);
}

TEST_CASE("meshOf: copes with lines that are none", "[unit][application][layers]")
{
    const LineMesh mesh = application::service::meshOf(layerOf({{{{3, 3}}, LineKind::Infill, false, 0.5},
                                                                {{{3, 3}, {3, 3}}, LineKind::Infill, false, 0.5},
                                                                {{{3, 3}, {5, 3}, {3, 3}}, LineKind::Infill, false, 0.5},
                                                                {{{3, 3}, {3.001, 3}, {3, 3.001}}, LineKind::OuterWall, true, 0.5}}),
                                                       0.2, 0.05);
    for (const auto& vertex : mesh.vertices)
        for (const float value : vertex.at)
            REQUIRE(std::isfinite(value));
    CHECK(mesh.box.max.x < 6.0);
}

TEST_CASE("Kinds of lines: each has a name and a colour", "[unit][application][layers]")
{
    for (const auto kind : application::service::kLineKinds)
        CHECK_FALSE(application::service::idOf(kind).empty());
    CHECK(application::service::idOf(LineKind::Support) == "support");
    CHECK(application::service::idOf(LineKind::Infill) == "infill");
    CHECK(application::service::colourOf(LineKind::OuterWall) != application::service::colourOf(LineKind::InnerWall));
}

TEST_CASE("sliceTask: what is shown is where the models are", "[unit][application][layers]")
{
    SceneService                       scene;
    const auto                         box = addBox(scene, {100, 50, 5}, {120, 80, 15});
    std::shared_ptr<const SlicedPrint> print;
    TaskManager                        tasks;
    tasks.submit(application::tasks::sliceTask(scene, {box}, slicedHere(), [&](const std::shared_ptr<const SlicedPrint>& done, const std::string&) { print = done; }));
    REQUIRE(print);
    CHECK(print->isOf({box}));
    CHECK_FALSE(print->isOf({box, box + 1}));
    CHECK(print->settings == slicedHere());
    REQUIRE(print->plates.size() == 1);
    const auto& plate = print->plates[0];
    CHECK(plate.layers.size() == 50);
    CHECK(plate.estimate.layers == 50);
    CHECK(print->estimate().grams == Approx(plate.estimate.grams));
    CHECK(plate.estimate.grams > 1.0);

    // The skirt is around it: only as high.
    REQUIRE(plate.looks.size() == 2); // its own, and what is around several: nothing
    const auto& look = plate.looks.front().box;
    CHECK(plate.looks.back().indices.empty());
    CHECK(look.min.z + print->origin.z == Approx(5.0));
    CHECK(look.max.z + print->origin.z == Approx(15.0));
    const auto middle = look.center() + print->origin;
    CHECK(middle.x == Approx(110.0).margin(0.2));
    CHECK(middle.y == Approx(65.0).margin(0.2));
}

TEST_CASE("sliceTask: tells when nothing can be shown", "[unit][application][layers]")
{
    SceneService scene;
    const auto   box      = addBox(scene, {0, 0, 0}, {10, 10, 400}); // too high
    int          answers  = 0;
    bool         anything = false;
    TaskManager  tasks;
    tasks.submit(application::tasks::sliceTask(scene, {box}, slicedHere(), [&](const std::shared_ptr<const SlicedPrint>& done, const std::string& why) {
        ++answers;
        anything = done != nullptr;
        CHECK_FALSE(why.empty());
    }));
    CHECK(answers == 1);
    CHECK_FALSE(anything);
}

TEST_CASE("gcodeTask: writes the same as slicing again would", "[unit][application][layers]")
{
    const tests::support::TempDir folder;
    SceneService                  scene;
    const auto                    first  = addBox(scene, {0, 0, 0}, {150, 150, 2});
    const auto                    second = addBox(scene, {400, 0, 0}, {550, 150, 1}); // on a plate of its own
    const auto                    textOf = [](const std::filesystem::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    std::shared_ptr<const SlicedPrint> print;
    PrintReport                        seen;
    PrintReport                        straight;
    TaskManager                        tasks;
    tasks.submit(application::tasks::sliceTask(scene, {first, second}, slicedHere(), [&](const std::shared_ptr<const SlicedPrint>& done, const std::string&) { print = done; }));
    REQUIRE(print);
    REQUIRE(print->plates.size() == 2);
    tasks.submit(application::tasks::gcodeTask(print, folder.path() / "seen.gcode", [&](const PrintReport& report) { seen = report; }));
    tasks.submit(application::tasks::printTask(scene, {first, second}, slicedHere(), folder.path() / "straight.gcode", [&](const PrintReport& report) { straight = report; }));
    REQUIRE(seen.files.size() == 2);
    REQUIRE(straight.files.size() == 2);
    CHECK(seen.models == 2);
    REQUIRE(seen.estimate);
    CHECK(seen.estimate->seconds == Approx(straight.estimate->seconds));
    for (std::size_t i = 0; i < 2; ++i)
    {
        CHECK(textOf(seen.files[i]).size() > 1000);
        CHECK(textOf(seen.files[i]) == textOf(straight.files[i]));
    }
    CHECK(std::distance(std::filesystem::directory_iterator(folder.path()), {}) == 4); // no file left over
}

TEST_CASE("gcodeObstacle: who prints no G-code from here", "[unit][application][printer_catalog]")
{
    using application::service::gcodeObstacle;
    CHECK(gcodeObstacle({}) == GcodeObstacle::None);
    CHECK(gcodeObstacle({{}, Printer{.id = {}, .manufacturer = "Prusa", .name = "MK4S", .volume = {}, .source = {}}}) == GcodeObstacle::None);
    CHECK(gcodeObstacle({{}, Printer{.id = {}, .manufacturer = "Prusa", .name = "SL1S", .technology = PrinterTechnology::Resin, .volume = {}, .source = {}}}) == GcodeObstacle::Resin);
    CHECK(gcodeObstacle({{}, Printer{.id = {}, .manufacturer = "Bambu Lab", .name = "A1", .volume = {}, .source = {}}}) == GcodeObstacle::OwnFiles);
}
