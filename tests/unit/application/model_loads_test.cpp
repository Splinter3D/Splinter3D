#include "application/service/model_loads.hpp"
#include "application/tasks/scene_editor.hpp"
#include "application/tasks/section_tasks.hpp"
#include "application/tasks/split_history.hpp"
#include "application/tasks/strain_tasks.hpp"
#include "application/tasks/task_manager.hpp"
#include "application/workflow/batch_runner.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/sectioning.hpp"
#include "geometry/section/stretch.hpp"
#include "support/meshes.hpp"
#include "support/temp_dir.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using application::service::ForceDirection;
using application::service::ModelLoads;
using application::service::SceneService;
using application::service::Vec3;
using application::service::vectorOf;
using application::tasks::SectionReport;
using application::tasks::StrainReport;
using application::tasks::TaskManager;
using application::tasks::TaskState;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using geometry::occt::Transform;
using geometry::section::toShape;
using tests::support::makeBox;
namespace tasks = application::tasks;

namespace
{
    struct LoadsFixture
    {
        SceneService scene;
        ModelLoads   loads;

        // A beam along X, 200 x 20 x 20 mm; its id.
        application::service::ModelId addBeam(const char* name = "beam.stl")
        {
            scene.add(name, toShape(makeBox({0, 0, 0}, {200, 20, 20})));
            return scene.models().back().id;
        }
    };
} // namespace

TEST_CASE("Model loads: the directions a force can take", "[application][loads]")
{
    const Vec3 normal{0.6, 0.0, 0.8};
    CHECK(vectorOf(ForceDirection::Down, normal) == Vec3{0, 0, -1});
    CHECK(vectorOf(ForceDirection::Up, normal) == Vec3{0, 0, 1});
    CHECK(vectorOf(ForceDirection::Into, normal) == Vec3{-0.6, -0.0, -0.8});
    CHECK(vectorOf(ForceDirection::OutOf, normal) == normal);
    CHECK(vectorOf(ForceDirection::Left, normal) == Vec3{-1, 0, 0});
    CHECK(vectorOf(ForceDirection::Right, normal) == Vec3{1, 0, 0});
    CHECK(vectorOf(ForceDirection::Front, normal) == Vec3{0, -1, 0});
    CHECK(vectorOf(ForceDirection::Back, normal) == Vec3{0, 1, 0});
}

TEST_CASE_METHOD(LoadsFixture, "Model loads: stick to their model, wherever it goes", "[application][loads]")
{
    const auto id = addBeam();
    scene.setTransform(0, Transform{.moveX = 50, .rotateZ = 90}); // along Y
    loads.addForce(scene, id, {{40, 200, 10}, {0, 1, 0}}, {0, 0, -30});
    loads.addHold(scene, id, {40, 0, 10});

    const auto own = loads.of(id);
    REQUIRE(own.forces.size() == 1);
    CHECK(length(own.forces[0].at - Vec3{200, 10, 10}) < 1e-9); // its far end
    REQUIRE(own.held.size() == 1);
    CHECK(length(own.held[0] - Vec3{0, 10, 10}) < 1e-9);
    CHECK_FALSE(own.weight);

    scene.setTransform(0, Transform{.rotateY = 90});
    const auto rows = loads.rows(scene, scene.ids());
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].name == "beam.stl");
    CHECK(rows[0].newtons == Approx(30.0));
    CHECK(length(rows[0].direction - Vec3{-1, 0, 0}) < 1e-9);
    CHECK_FALSE(rows[1].isForce);
}

TEST_CASE_METHOD(LoadsFixture, "Model loads: changed, removed, copied and carried over", "[application][loads]")
{
    const auto id    = addBeam();
    const auto other = addBeam("other.stl");
    for (const double x : {50.0, 100.0, 150.0})
        loads.addForce(scene, id, {{x, 10, 20}, {0, 0, 1}}, {0, 0, x > 120.0 ? 10.0 : -10.0});
    loads.addHold(scene, id, {0, 10, 10});

    auto rows = loads.rows(scene, scene.ids());
    REQUIRE(rows.size() == 4);
    loads.setNewtons(rows[1], 25.0);
    loads.setNewtons(rows[3], 25.0); // holds have none
    CHECK(loads.of(id).forces[1].newtons == Vec3{0, 0, -25});
    loads.remove(rows[0]);
    rows = loads.rows(scene, scene.ids());
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].newtons == Approx(25.0));

    loads.copy(id, other);
    CHECK(loads.of(other) == loads.of(id));
    ModelLoads elsewhere;
    elsewhere.adopt(loads);
    CHECK(elsewhere.rows(scene, scene.ids()) == loads.rows(scene, scene.ids()));

    while (!(rows = loads.rows(scene, {id})).empty())
        loads.remove(rows.front());
    CHECK(loads.of(id).empty());
    CHECK(loads.marks(id, 10.0).forces.isNull());
    CHECK_FALSE(loads.of(other).empty());
}

TEST_CASE_METHOD(LoadsFixture, "Model loads: a force is turned, made stronger and put elsewhere", "[application][loads]")
{
    const auto id = addBeam();
    scene.setTransform(0, Transform{.moveX = 50, .rotateZ = 90}); // along Y: its far end faces that way
    const Vec3 end{0, 1, 0};
    loads.addForce(scene, id, {{40, 200, 10}, end}, {0, 0, -30}, ForceDirection::Down);
    loads.addForce(scene, id, {{40, 100, 20}, {0, 0, 1}}, {0, 0, -5}, ForceDirection::Into);
    loads.addForce(scene, id, {{40, 50, 20}, {0, 0, 1}}, {3, 0, -4});
    loads.addHold(scene, id, {40, 0, 10});
    const auto rows = [&] { return loads.rows(scene, {id}); };
    CHECK(rows()[0].way == ForceDirection::Down);
    CHECK(rows()[1].way == ForceDirection::Into); // as it was asked for: on a flat top, it is down as well
    CHECK_FALSE(rows()[2].way);

    loads.edit(scene, rows()[0], ForceDirection::OutOf, 180.0);
    CHECK(rows()[0].way == ForceDirection::OutOf);
    CHECK(rows()[0].newtons == Approx(180.0));
    CHECK(length(rows()[0].direction - end) < 1e-9);
    CHECK(length(loads.of(id).forces[0].newtons - Vec3{180, 0, 0}) < 1e-9); // its own axes
    CHECK(length(loads.of(id).forces[0].at - Vec3{200, 10, 10}) < 1e-9);    // where it was
    loads.edit(scene, rows()[2], std::nullopt, 10.0);
    CHECK(length(rows()[2].direction - Vec3{0.6, 0, -0.8}) < 1e-9);
    CHECK(rows()[2].newtons == Approx(10.0));

    // Pulled out of the end, then out of the top; a push down stays one, whatever it is on.
    loads.move(scene, rows()[0], {{40, 150, 20}, {0, 0, 1}});
    CHECK(length(rows()[0].direction - Vec3{0, 0, 1}) < 1e-9);
    CHECK(rows()[0].newtons == Approx(180.0));
    CHECK(length(loads.of(id).forces[0].at - Vec3{150, 10, 20}) < 1e-9);
    CHECK(bounds(geometry::section::fromShape(loads.marks(id, 40.0).forces)).max.z == Approx(60.0)); // drawn from there on
    loads.edit(scene, rows()[1], ForceDirection::Down, 5.0);
    loads.move(scene, rows()[1], {{40, 200, 10}, end});
    CHECK(length(rows()[1].direction - Vec3{0, 0, -1}) < 1e-9);
    CHECK(rows()[1].way == ForceDirection::Down);
    loads.move(scene, rows()[3], {{45, 0, 5}, {0, -1, 0}});
    CHECK(length(loads.of(id).held[0] - Vec3{0, 5, 5}) < 1e-9);

    // It turned with its model since: no longer down.
    scene.setTransform(0, Transform{.rotateX = 30});
    CHECK_FALSE(rows()[1].way);
    CHECK(rows()[0].way == ForceDirection::OutOf);

    // Holds have no direction, and what is gone can't change.
    const auto before = loads.of(id);
    loads.edit(scene, rows()[3], ForceDirection::Up, 9.0);
    auto gone  = rows()[0];
    gone.index = 7;
    loads.edit(scene, gone, ForceDirection::Up, 9.0);
    loads.move(scene, gone, {{0, 0, 0}, end});
    gone.model = 999;
    loads.edit(scene, gone, ForceDirection::Up, 9.0);
    loads.move(scene, gone, {{0, 0, 0}, end});
    CHECK(loads.of(id) == before);
}

TEST_CASE_METHOD(LoadsFixture, "Model loads: know which way a surface faces once it is stretched", "[application][loads]")
{
    const auto id = addBeam();
    loads.addForce(scene, id, {{100, 10, 20}, {0.6, 0, 0.8}}, {6, 0, 8}, ForceDirection::OutOf);
    loads.stretch(id, geometry::section::scaling({2, 1, 1}));
    CHECK_FALSE(loads.rows(scene, {id})[0].way); // it goes the same way, the surface no longer faces it
    loads.edit(scene, loads.rows(scene, {id})[0], ForceDirection::OutOf, 10.0);
    const double steep = std::hypot(0.3, 0.8);
    CHECK(length(loads.rows(scene, {id})[0].direction - Vec3{0.3 / steep, 0, 0.8 / steep}) < 1e-9);
}

TEST_CASE_METHOD(LoadsFixture, "Model loads: arrows end where they push, and start where they pull", "[application][loads]")
{
    const auto id = addBeam();
    loads.addForce(scene, id, {{100, 10, 20}, {0, 0, 1}}, {0, 0, -5});
    loads.addHold(scene, id, {0, 10, 10});
    const auto arrow = geometry::section::fromShape(loads.marks(id, 40.0).forces);
    CHECK(isClosed(arrow));
    CHECK(volumeOf(arrow) > 0.0);
    CHECK(bounds(arrow).min.z == Approx(20.0));
    CHECK(bounds(arrow).max.z == Approx(60.0));
    const auto ball = geometry::section::fromShape(loads.marks(id, 40.0).holds);
    CHECK(isClosed(ball));
    CHECK(volumeOf(ball) > 0.0);
    CHECK(length((bounds(ball).min + bounds(ball).max) * 0.5 - Vec3{0, 10, 10}) < 1e-3);

    loads.remove(loads.rows(scene, {id})[0]);
    loads.addForce(scene, id, {{100, 10, 20}, {0, 0, 1}}, {0, 0, 5});
    const auto pull = bounds(geometry::section::fromShape(loads.marks(id, 40.0).forces));
    CHECK(pull.min.z == Approx(20.0));
    CHECK(pull.max.z == Approx(60.0));
}

TEST_CASE_METHOD(LoadsFixture, "Strain task: works out how strained a model is where it lies", "[application][tasks][loads]")
{
    TaskManager manager;
    const auto  id     = addBeam();
    const auto  strain = [&](const application::service::Loads& bears, const geometry::section::Core& core = {}) {
        std::optional<StrainReport> report;
        auto                        task = tasks::strainTask(scene, id, bears, core, [&](const StrainReport& result) { report = result; });
        CHECK(task.name == "Strain in beam.stl");
        CHECK(task.writes.empty());
        manager.submit(std::move(task));
        REQUIRE(report);
        return *report;
    };
    // Held at one end, 10 N down at the other: 1.5 MPa where it is held, for 17 / 3 allowed.
    scene.setTransform(0, Transform{.moveX = -70, .moveZ = 30, .rotateZ = 45});
    application::service::Loads bears;
    for (const double y : {1.0, 7.0, 13.0, 19.0})
        for (const double z : {1.0, 7.0, 13.0, 19.0})
            bears.held.push_back({0, y, z});
    bears.forces      = {{{200, 10, 20}, {0, 0, -10}}};
    const auto report = strain(bears);
    CHECK(report.model == id);
    CHECK(strain(bears, {.stiffness = geometry::section::LayeredStiffness::even(0.05, 0.35), .plastic = 0.2, .walls = 1.35, .caps = 0.8}).worst > 1.5 * report.worst); // with little inside
    CHECK(report.worst == Approx(10.0 * 200.0 * 6.0 / (20.0 * 20.0 * 20.0) / (17.0 / 3.0)).epsilon(0.2));                                                              // the held end can't narrow: a little more there
    CHECK(report.scale == Approx(report.worst));
    // At the held end, which stands at (-70, 0, 30) and points half left.
    CHECK(std::hypot(report.worstAt.x + 70.0, report.worstAt.y, report.worstAt.z - 30.0) < 35.0);
    CHECK_FALSE(report.isLoose);
    REQUIRE(report.shades);
    // Drawn with triangles small enough to show where it changes: a bar only has corners.
    CHECK(report.shades->shades.size() > 500);
    CHECK(report.shades->shades.size() == static_cast<std::size_t>(report.shades->shape.mesh()->NbNodes()));
    CHECK(std::ranges::max(report.shades->shades) > 0.999F);
    CHECK(scene.find(report.model)->shape.mesh()->NbNodes() == 8); // the model itself is left alone

    // Its weight pulls it to the ground, whichever way it is turned: a beam standing on its end bears more than one lying.
    application::service::Loads weight;
    weight.weight      = true;
    const double lying = strain(weight).worst;
    scene.setTransform(0, Transform{.rotateY = 90});
    CHECK(strain(weight).worst > 3.0 * lying);

    // No triangles, no strain.
    scene.add("nothing.stl", geometry::occt::Shape());
    const auto failed = manager.snapshot(manager.submit(tasks::strainTask(scene, scene.models().back().id, weight, {}, {})));
    REQUIRE(failed);
    CHECK(failed->state == TaskState::Failed);
}

TEST_CASE_METHOD(LoadsFixture, "Section task: joints are made for what the model bears", "[application][tasks][section][loads]")
{
    tasks::SceneServiceEditor editor(scene);
    TaskManager               manager;
    const auto                split = [&](double newtons, const std::string& joint) {
        scene.clear();
        scene.add("arm.stl", toShape(makeBox({0, 0, 0}, {300, 50, 50})));
        scene.setTransform(0, Transform{.moveX = 10, .moveY = 5, .rotateZ = 90});
        const auto                   id = scene.models()[0].id;
        application::service::Loads  bears;
        std::optional<SectionReport> report;
        if (newtons > 0.0)
        {
            loads = {};
            loads.addForce(scene, id, {{-15, 300, 50}, {0, 0, 1}}, {0, 0, -newtons}); // its far end
            for (const double x : {-39.0, -15.0, 9.0})
                for (const double z : {1.0, 25.0, 49.0})
                    loads.addHold(scene, id, {x, 0, z});
            bears = loads.of(id);
        }
        manager.submit(tasks::sectionTask(scene, editor, id, {.volume = {.width = 220, .depth = 220, .height = 250}, .joint = joint, .loads = bears},
                                          [&](const SectionReport& result) { report = result; }));
        REQUIRE(report);
        return *report;
    };
    const auto idle = split(0.0, "auto");
    CHECK(idle.safety == 0.0);
    CHECK(idle.shades.empty());
    REQUIRE(idle.jointTypes.size() == 1);
    CHECK_THAT(idle.jointTypes[0], ContainsSubstring(": " + std::to_string(idle.joints)));

    const auto loaded = split(60.0, "auto");
    CHECK(loaded.warnings.empty());
    CHECK(loaded.safety >= 3.0);
    CHECK(std::isfinite(loaded.safety));
    CHECK(loaded.strain > 0.0);
    CHECK(loaded.strain < 1.0);
    REQUIRE(loaded.shades.size() == loaded.models.size());
    for (std::size_t i = 0; i < loaded.models.size(); ++i)
        CHECK(loaded.shades[i]->shades.size() == static_cast<std::size_t>(loaded.shades[i]->shape.mesh()->NbNodes()));
    // One of the parts is held: it is the one that is strained the most.
    const auto mostOf = [](const tasks::StrainShades& shades) { return std::ranges::max(shades->shades); };
    CHECK(std::max(mostOf(loaded.shades[0]), mostOf(loaded.shades[1])) > 0.9F);
    CHECK(split(60.0, "pegs").jointTypes.empty()); // as asked: nothing to tell

    const auto broken = split(20'000.0, "tenons");
    REQUIRE(broken.warnings.size() == 2);
    CHECK_THAT(broken.warnings[0], ContainsSubstring("more than the model itself can safely bear"));
    CHECK_THAT(broken.warnings[1], ContainsSubstring("Joints too weak for these forces"));
    CHECK_THAT(broken.warnings[1], ContainsSubstring("1\u20132"));
}

TEST_CASE_METHOD(LoadsFixture, "Assembly strain: the parts bear their forces together, and so do their joints", "[application][tasks][section][loads][joint_strain]")
{
    using application::service::Placement;
    tasks::SceneServiceEditor editor(scene);
    TaskManager               manager;
    tasks::SplitHistory       history;
    scene.add("arm.stl", toShape(makeBox({0, 0, 0}, {300, 50, 50})));
    scene.setTransform(0, Transform{.moveX = 10, .moveY = 5, .rotateZ = 90}); // along Y
    const auto model  = scene.models()[0].id;
    const auto before = application::service::placementOf(scene.models()[0].transform);
    loads.addForce(scene, model, {{-15, 305, 25}, {0, 1, 0}}, {0, 0, -60}, ForceDirection::Down); // its far end
    for (const double x : {-39.0, 9.0})
        for (const double z : {1.0, 49.0})
            loads.addHold(scene, model, {x, 5, z});
    std::optional<SectionReport> split;
    manager.submit(tasks::sectionTask(scene, editor, model, {.volume = {.width = 120, .depth = 120, .height = 120}, .loads = loads.of(model)}, [&](const SectionReport& result) { split = result; }));
    REQUIRE(split);
    REQUIRE(split->models.size() >= 3);
    history.add(*split);

    // Each force and hold goes on with its part.
    ModelLoads::Parts parts{.models = split->models, .places = {}, .forces = split->forcesOn, .holds = split->holdsOn};
    for (const auto& part : split->assembly->parts)
        parts.places.push_back(inverse(before).after(part.assembled));
    REQUIRE(parts.forces.size() == 1);
    REQUIRE(parts.holds.size() == 4);
    CHECK(parts.forces[0] != parts.holds[0]);
    loads.share(model, parts);
    CHECK(loads.of(model).forces.size() == 1); // for when the split is undone
    CHECK(loads.of(split->models[parts.forces[0]]).forces.size() == 1);
    CHECK(loads.of(split->models[parts.holds[0]]).held.size() == 4);

    const auto assemblies = history.assemblies(scene.ids());
    REQUIRE(assemblies.size() == 1);
    const auto& whole = assemblies.front();
    REQUIRE(whole.isWhole);
    CHECK(whole.bonds.size() == split->assembly->connections.size());
    const auto bears = tasks::loadsOn(whole, loads, false);
    REQUIRE(bears.forces.size() == 1);
    CHECK(length(bears.forces[0].at - Vec3{-15, 305, 25}) < 1e-6); // where they were, wherever the plates are
    CHECK(length(bears.forces[0].newtons - Vec3{0, 0, -60}) < 1e-9);

    const auto strain = [&](const application::service::Loads& on) {
        std::optional<StrainReport> report;
        manager.submit(tasks::assemblyStrainTask(scene, whole, on, {}, [&](const StrainReport& result) { report = result; }));
        REQUIRE(report);
        return *report;
    };
    // Worked out again from the parts, it is what the split said.
    const auto again = strain(bears);
    const auto told  = tasks::strainOfSplit(*split, whole, {});
    REQUIRE(told);
    CHECK(again.model == split->models.front());
    CHECK(again.worst == Approx(split->strain).epsilon(1e-3));
    CHECK(told->worst == split->strain);
    REQUIRE(again.parts.size() == split->models.size());
    REQUIRE(again.worstJoint() != nullptr);
    REQUIRE(told->worstJoint() != nullptr);
    CHECK(again.worstJoint()->joint.strain == Approx(3.0 / split->safety).epsilon(0.01));
    CHECK(told->worstJoint()->joint.strain == Approx(3.0 / split->safety).epsilon(1e-6));
    REQUIRE(again.joints.size() == split->joints);
    REQUIRE(told->joints.size() == split->joints);
    for (std::size_t i = 0; i < again.joints.size(); ++i)
    {
        CHECK(length(again.joints[i].joint.at - told->joints[i].joint.at) < 1e-6);
        CHECK(again.joints[i].joint.strain == Approx(told->joints[i].joint.strain).epsilon(0.02).margin(1e-3));
    }
    REQUIRE(again.balls != nullptr);
    CHECK(again.balls->shades.size() == static_cast<std::size_t>(again.balls->shape.mesh()->NbNodes()));
    CHECK_FALSE(again.isBare);
    CHECK(again.isSure);

    // Twice the force: twice the strain, in the plastic and in the joints.
    auto twice              = bears;
    twice.forces[0].newtons = twice.forces[0].newtons * 2.0;
    const auto more         = strain(twice);
    CHECK(more.worst == Approx(2.0 * again.worst).epsilon(1e-3));
    CHECK(more.worstJoint()->joint.strain == Approx(2.0 * again.worstJoint()->joint.strain).epsilon(1e-3));

    // A part that is gone leaves nothing to put together.
    auto left = scene.ids();
    left.erase(left.begin());
    CHECK_FALSE(history.assemblies(left).front().isWhole);
}

TEST_CASE_METHOD(LoadsFixture, "Model loads: put, and told, as models are shown", "[application][loads]")
{
    const auto id = addBeam();
    scene.setTransform(0, Transform{.rotateY = 90}); // on its plate, it stands
    bool isShown = true;
    loads.setShownAt([&](application::service::ModelId) { return isShown ? std::optional(Transform{.moveX = 1000}) : std::nullopt; });
    loads.addForce(scene, id, {{1200, 10, 10}, {1, 0, 0}}, {0, 0, -5}, ForceDirection::Down);
    CHECK(length(loads.of(id).forces[0].at - Vec3{200, 10, 10}) < 1e-9);
    CHECK(loads.rows(scene, {id})[0].way == ForceDirection::Down);
    isShown = false;
    CHECK(loads.rows(scene, {id})[0].direction.x == Approx(-1.0));
}

TEST_CASE_METHOD(LoadsFixture, "Loads batch steps: forces in the scene, on models as they lie", "[application][batch][loads]")
{
    const tests::support::TempDir      dir;
    std::ostringstream                 log;
    application::workflow::BatchRunner runner(scene, log);
    const auto                         run    = [&](const std::string& step) { return runner.run(R"({"steps": [)" + step + "]}", dir.path()); };
    const std::string                  loaded = R"("forces": [{"at": [10, 200, 20], "newtons": [0, 0, -10]}], "held": [[1, 0, 1], [19, 0, 1], [1, 0, 19], [19, 0, 19]], "weight": true)";
    addBeam();
    scene.setTransform(0, Transform{.moveX = 20, .rotateZ = 90});

    auto result = run(R"({"strain": {)" + loaded + "}}");
    CHECK(result.error.empty());
    CHECK_THAT(log.str(), ContainsSubstring("strain in 'beam.stl': "));
    CHECK_THAT(log.str(), ContainsSubstring(" % of what is safe at ["));
    CHECK(scene.size() == 1);

    result = run(R"({"section": {"volume": [120, 120, 120], "joint": "auto", )" + loaded + "}}");
    CHECK(result.error.empty());
    CHECK(scene.size() >= 2);
    CHECK_THAT(log.str(), ContainsSubstring(": joints: "));
    CHECK_THAT(log.str(), ContainsSubstring("the weakest joint holds "));

    struct Case
    {
        const char* step;
        const char* error;
    };

    const Case cases[] = {
        {R"({"strain": 3})", "expected an object"},
        {R"({"strain": {}})", "\"forces\" or \"weight\" is needed"},
        {R"({"strain": {"forces": {}}})", "\"forces\" must be a list"},
        {R"({"strain": {"forces": [[1, 2, 3]]}})", "must be an object with \"at\" and \"newtons\""},
        {R"({"strain": {"forces": [{"at": [1, 2], "newtons": [0, 0, 1]}]}})", "\"at\" must be an array of 3 numbers"},
        {R"({"strain": {"weight": true, "held": [4]}})", "each of \"held\" must be an array of 3 numbers"},
        {R"({"strain": {"weight": "heavy"}})", "\"weight\" must be true or false"},
        {R"({"section": {"volume": [100, 90, 100], "weight": 1}})", "\"weight\" must be true or false"},
        {R"({"strain": {"weight": true, "target": 99}})", "no such target"},
    };
    for (const auto& [step, error] : cases)
    {
        CAPTURE(step);
        CHECK_THAT(run(step).error, ContainsSubstring(error));
    }
}
