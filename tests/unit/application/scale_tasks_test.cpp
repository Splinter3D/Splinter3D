#include "application/service/length_unit.hpp"
#include "application/service/model_loads.hpp"
#include "application/service/scene_geometry.hpp"
#include "application/service/scene_service.hpp"
#include "application/tasks/scale_tasks.hpp"
#include "application/tasks/scene_editor.hpp"
#include "application/tasks/task_manager.hpp"
#include "application/workflow/batch_runner.hpp"
#include "geometry/section/mesh.hpp"
#include "support/meshes.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using application::service::LengthUnit;
using application::service::ModelId;
using application::service::ModelLoads;
using application::service::parseLength;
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
    struct ScaleFixture
    {
        SceneService       scene;
        SceneServiceEditor editor{scene};
        TaskManager        manager;

        ModelId add(const Vec3& size, const Transform& where = {})
        {
            scene.add("box.stl", toShape(makeBox({0, 0, 0}, size)));
            scene.setTransform(static_cast<int>(scene.size()) - 1, where);
            return scene.models().back().id;
        }

        std::string scale(const std::vector<ModelId>& ids, const Vec3& factors, tasks::Scaled done = {})
        {
            const auto snapshot = manager.snapshot(manager.submit(tasks::scaleTask(scene, editor, ids, factors, std::move(done))));
            return snapshot && snapshot->state == TaskState::Failed ? snapshot->error : std::string();
        }

        [[nodiscard]] service::Box3 boxOf(const std::vector<ModelId>& ids) const
        {
            return tasks::boxAround(scene, ids).value_or(service::Box3{});
        }
    };

    void checkBox(const service::Box3& box, const Vec3& min, const Vec3& max)
    {
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            CAPTURE(axis);
            CHECK(box.min[axis] == Approx(min[axis]).margin(1e-4));
            CHECK(box.max[axis] == Approx(max[axis]).margin(1e-4));
        }
    }
} // namespace

TEST_CASE("Length units: what people type", "[application][scale]")
{
    CHECK(parseLength("120") == Approx(120.0));
    CHECK(parseLength("12.5cm") == Approx(125.0));
    CHECK(parseLength(" 3 in ") == Approx(76.2));
    CHECK(parseLength("0.5 M") == Approx(500.0));
    CHECK(parseLength("1 ft") == Approx(304.8));
    CHECK(parseLength("2ft") == Approx(609.6));
    CHECK(parseLength("1.5e2mm") == Approx(150.0));
    for (const char* text : {"", "cm", "0", "-3 cm", "3 parsecs", "3 cm wide", "3 5 cm", "nan", "1e999"})
    {
        CAPTURE(text);
        CHECK_FALSE(parseLength(text).has_value());
    }
    CHECK(service::infoOf(LengthUnit::Inch).millimeters == 25.4);
    CHECK(service::lengthUnitOf("CM") == LengthUnit::Centimeter);
    CHECK_FALSE(service::lengthUnitOf("").has_value());
}

TEST_CASE_METHOD(ScaleFixture, "scaleTask: a model grows from the middle of what it stands on", "[application][scale]")
{
    const auto id = add({10, 20, 30}, {.moveX = 100, .moveY = 50, .moveZ = 5});
    REQUIRE(scale({id}, {2, 2, 2}).empty());
    checkBox(boxOf({id}), {95, 40, 5}, {115, 80, 65});
    CHECK(tasks::scaleOf(*scene.find(id)) == Approx(2.0));

    REQUIRE(scale({id}, {1, 1, 0.25}).empty());
    checkBox(boxOf({id}), {95, 40, 5}, {115, 80, 20});
    CHECK(tasks::scaleOf(*scene.find(id)) == Approx(1.25992).epsilon(1e-4)); // the cube root of 2
}

TEST_CASE_METHOD(ScaleFixture, "scaleTask: along the scene's axes, for a model that is turned", "[application][scale]")
{
    const auto id = add({10, 20, 30}, {.rotateZ = 90}); // from -20 to 0 along X
    REQUIRE(scale({id}, {3, 1, 1}).empty());
    checkBox(boxOf({id}), {-40, 0, 0}, {20, 10, 30});
    CHECK(scene.transform(0).rotateZ == Approx(90.0));
}

TEST_CASE_METHOD(ScaleFixture, "scaleTask: several models keep their places among one another", "[application][scale]")
{
    const auto a = add({10, 10, 10});
    const auto b = add({10, 10, 10}, {.moveX = 20, .moveZ = 10});
    REQUIRE(scale({a, b}, {2, 2, 2}).empty());
    checkBox(boxOf({a}), {-15, -5, 0}, {5, 15, 20});
    checkBox(boxOf({b}), {25, -5, 20}, {45, 15, 40});
}

TEST_CASE_METHOD(ScaleFixture, "scaleTask: forgets B-Reps, and tells how each model changed", "[application][scale]")
{
    const auto id = add({10, 10, 10});
    scene.setBRep(id, scene.find(id)->shape);
    ModelLoads loads;
    loads.addForce(scene, id, {{5, 5, 10}, {0, 0, 1}}, {0, 0, -3});
    REQUIRE(scale({id}, {2, 2, 2}, [&](ModelId model, const service::Linear& how) { loads.stretch(model, how); }).empty());
    CHECK(scene.brep(id) == nullptr);
    const auto moved = loads.of(id);
    REQUIRE(moved.forces.size() == 1);
    CHECK(moved.forces[0].at == Vec3{10, 10, 20});
    CHECK(moved.forces[0].newtons == Vec3{0, 0, -3}); // as strong as it was

    CHECK_FALSE(scale({ModelId{999}}, {2, 2, 2}).empty());
}

TEST_CASE("BatchRunner: scale gives models the size wanted", "[application][batch][scale]")
{
    SceneService       scene;
    std::ostringstream log;
    BatchRunner        runner{scene, log};
    scene.add("box.stl", toShape(makeBox({0, 0, 0}, {10, 20, 40})));
    const auto sizeAfter = [&](const std::string& step) {
        const auto result = runner.run(R"({"steps": [{"scale": )" + step + "}]}", ".");
        INFO(result.error);
        REQUIRE(result.ok);
        return tasks::boxAround(scene, scene.ids())->size();
    };
    const auto check = [](const Vec3& size, const Vec3& expected) {
        for (std::size_t axis = 0; axis < 3; ++axis)
            CHECK(size[axis] == Approx(expected[axis]).margin(1e-3));
    };
    check(sizeAfter(R"({"height": "8 cm"})"), {20, 40, 80});
    check(sizeAfter(R"({"percent": 50})"), {10, 20, 40});
    check(sizeAfter(R"({"width": 25.4, "depth": "1 in"})"), {25.4, 25.4, 40});
    CHECK_THAT(log.str(), ContainsSubstring("scale all to 25.4 x 25.4 x 40.0 mm"));

    const auto errorOf = [&](const std::string& step) {
        return runner.run(R"({"steps": [{"scale": )" + step + "}]}", ".").error;
    };
    CHECK_THAT(errorOf("{}"), ContainsSubstring("\"percent\""));
    CHECK_THAT(errorOf(R"({"percent": 50, "width": 3})"), ContainsSubstring("either"));
    CHECK_THAT(errorOf(R"({"percent": -5})"), ContainsSubstring("positive"));
    CHECK_THAT(errorOf(R"({"height": "tall"})"), ContainsSubstring("\"height\" must be a length"));
    CHECK_THAT(errorOf(R"({"height": 0})"), ContainsSubstring("\"height\" must be a length"));
    CHECK_THAT(errorOf(R"({"target": 4, "percent": 50})"), ContainsSubstring("no such target"));
}
