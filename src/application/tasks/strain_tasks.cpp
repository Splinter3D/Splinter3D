#include "strain_tasks.hpp"

#include "application/tasks/section_monitor.hpp"
#include "geometry/section/error.hpp"
#include "geometry/section/joint.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/placement.hpp"
#include "geometry/section/strain.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/logger/logger.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/threading/dispatcher.hpp"
#include "platform/threading/loop_team.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace application::tasks
{
    namespace
    {
        namespace section = geometry::section;
        using platform::locale::tr;
        using Problem = std::optional<std::string>;

        constexpr const char* kStrainOperation = "model.strain";
    } // namespace

    Task strainTask(const service::SceneService& scene, service::ModelId id, const service::Loads& loads, const section::Core& core, std::function<void(const StrainReport&)> done)
    {
        struct State
        {
            geometry::occt::Shape shape;
            section::Loads        loads; // the model stays where it is: they come to it
            section::Placement    placement;
            StrainReport          report;
        };

        const auto        state = std::make_shared<State>();
        const auto*       model = scene.find(id);
        const std::string name  = model != nullptr ? model->name : tr("tasks.model_fallback");

        Task task;
        task.name      = tr("tasks.name.strain", {{"name", name}});
        task.operation = kStrainOperation;
        task.reads     = {id};
        task.prepare   = [&scene, id, name = name, loads = loads, state] {
            const auto* found = scene.find(id);
            if (found == nullptr)
                return Problem(tr("tasks.error.model_gone", {{"name", name}}));
            state->shape        = found->shape; // a handle copy
            state->loads        = loads;
            state->placement    = section::fromTransform(found->transform);
            state->loads.down   = section::inverse(state->placement.rotation) * section::Vec3{0.0, 0.0, -1.0};
            state->report.model = id;
            state->report.name  = name;
            return Problem();
        };
        task.work = [state, core = core](TaskContext& context) {
            platform::telemetry::annotate("triangles", static_cast<double>(state->shape.triangleCount()));
            try
            {
                platform::threading::LoopTeam::run(platform::threading::Dispatcher::getInstance(), [&](platform::threading::LoopTeam& team) {
                    const section::Monitor monitor = monitorOf(context, team);
                    auto                   mesh    = section::fromShape(state->shape, monitor);
                    section::repair(mesh, monitor);
                    monitor.report(0.2);
                    section::JointSettings joints;
                    joints.material.core = core;
                    const section::Strain strain(mesh, state->loads, joints.material, {.safety = joints.safety}, monitor);
                    monitor.report(0.9);
                    auto& report   = state->report;
                    report.worst   = strain.worst();
                    report.worstAt = state->placement(strain.worstAt());
                    report.isLoose = strain.field().isLoose();
                    report.isSure  = strain.field().isSure();
                    report.scale   = strain.scale();
                    auto drawing   = section::drawStrain(strain, state->shape, {}, report.scale, monitor);
                    report.shades  = std::make_shared<const StrainDrawing>(StrainDrawing{std::move(drawing.shape), std::move(drawing.shades)});
                });
            }
            catch (const section::SectionError& error)
            {
                platform::logger::clog("[strain] ", error.what());
                throw std::runtime_error(tr("tasks.error.section_mesh"));
            }
        };
        task.apply = [state, done = std::move(done)] {
            platform::logger::clog("[strain] '", state->report.name, "': ", state->report.worst, " of what is safe at worst");
            if (done)
                done(state->report);
        };
        return task;
    }
} // namespace application::tasks
