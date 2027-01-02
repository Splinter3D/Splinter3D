#include "union_tasks.hpp"

#include "application/tasks/model_names.hpp"
#include "application/tasks/paint_tasks.hpp"
#include "application/tasks/section_monitor.hpp"
#include "application/tasks/section_tasks.hpp"
#include "geometry/section/error.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/parallel.hpp"
#include "geometry/section/placement.hpp"
#include "geometry/section/unite.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/logger/logger.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/threading/dispatcher.hpp"
#include "platform/threading/loop_team.hpp"

#include <algorithm>
#include <memory>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <utility>

namespace application::tasks
{
    namespace
    {
        namespace section = geometry::section;
        using platform::locale::tr;
        using MeshPrecision = geometry::occt::Shape::Precision;
        using Problem       = std::optional<std::string>;

        // As for splitting: small ones would teach the Dispatcher to give big ones a single worker.
        constexpr const char* kUnionOperation      = "model.union";
        constexpr const char* kLargeUnionOperation = "model.union.large";

        struct Source
        {
            std::string           name;
            geometry::occt::Shape shape;
            section::Placement    placement;
        };

        // What work() leaves to apply().
        struct Union
        {
            std::vector<Source>       sources;
            geometry::occt::Shape     shape;
            geometry::occt::Transform transform;
            std::size_t               solids = 0;

            PaintTransfer                         paint; // of the sources
            std::shared_ptr<const service::Paint> painted;
        };

        // A model's triangles, where they are in the scene.
        section::Mesh placed(const Source& source, const section::Monitor& monitor)
        {
            auto mesh = section::fromShape(source.shape, monitor);
            section::forEachItem(monitor, mesh.vertices.size(), [&](std::size_t i) { mesh.vertices[i] = source.placement(mesh.vertices[i]); });
            if (!section::repair(mesh, monitor))
                throw std::runtime_error(tr("tasks.error.union_open", {{"name", source.name}}));
            return mesh;
        }

        void unite(Union& state, const section::Monitor& monitor)
        {
            constexpr double           kRead = 0.3; // of the time it takes
            std::vector<section::Mesh> meshes;
            for (const Source& source : state.sources)
            {
                const auto count = static_cast<double>(state.sources.size());
                const auto index = static_cast<double>(meshes.size());
                meshes.push_back(placed(source, monitor.part(kRead * index / count, kRead * (index + 1.0) / count)));
            }
            auto united  = section::unite(std::move(meshes), monitor.part(kRead, 0.95));
            state.solids = united.solids;

            // A model is turned around its origin: that is its middle.
            section::Mesh& mesh = united.mesh;
            if (!state.paint.isBlank())
            {
                state.paint.prepare(monitor.parallelFor);
                state.painted = state.paint.onto(
                    mesh.triangles.size(),
                    [&](std::size_t i) {
                        const auto [a, b, c] = mesh.corners(mesh.triangles[i]);
                        return geometry::paint::Spot{(a + b + c) * (1.0 / 3.0), cross(b - a, c - a)};
                    },
                    monitor.parallelFor);
            }
            const section::Vec3 middle = section::bounds(mesh, monitor).center();
            section::forEachItem(monitor, mesh.vertices.size(), [&](std::size_t i) { mesh.vertices[i] = mesh.vertices[i] - middle; });
            const bool precise = std::ranges::any_of(state.sources, [](const Source& source) { return source.shape.precision() == MeshPrecision::Double; });
            state.shape        = section::toShape(mesh, precise ? MeshPrecision::Double : MeshPrecision::Single, monitor);
            state.transform    = section::toTransform({{}, middle});
        }
    } // namespace

    bool isBeingReplaced(const TaskManager& tasks, service::ModelId id)
    {
        return isBeingSplit(tasks, id) || tasks.hasPending(kUnionOperation, id) || tasks.hasPending(kLargeUnionOperation, id);
    }

    Task unionTask(service::SceneService&                  scene,
                   SceneEditor&                            editor,
                   const std::vector<service::ModelId>&    ids,
                   std::function<void(const UnionReport&)> done)
    {
        const std::size_t triangles = std::accumulate(ids.begin(), ids.end(), std::size_t{0}, [&](std::size_t sum, service::ModelId id) {
            const auto* model = scene.find(id);
            return model != nullptr ? sum + static_cast<std::size_t>(model->shape.triangleCount()) : sum;
        });
        const auto        state     = std::make_shared<Union>();

        Task task;
        task.name      = tr("tasks.name.union", {{"count", std::to_string(ids.size())}});
        task.operation = triangles >= kLargeSectionTriangles ? kLargeUnionOperation : kUnionOperation;
        task.writes    = ids;
        task.prepare   = [&scene, ids = ids, state] {
            if (ids.size() < 2)
                return Problem(tr("tasks.error.union_few"));
            state->sources.clear();
            state->paint = {};
            for (const auto id : ids)
            {
                const auto* model = scene.find(id);
                if (model == nullptr)
                    return Problem(tr("tasks.error.model_gone", {{"name", nameOf(scene, id)}}));
                state->sources.push_back({model->name, model->shape, section::fromTransform(model->transform)}); // handle copies
                state->paint.add(*model);
            }
            return Problem();
        };
        task.work = [state, triangles](TaskContext& context) {
            platform::telemetry::annotate("triangles", static_cast<double>(triangles));
            try
            {
                platform::threading::LoopTeam::run(platform::threading::Dispatcher::getInstance(),
                                                   [&](platform::threading::LoopTeam& team) { unite(*state, monitorOf(context, team)); });
            }
            catch (const section::SectionError& error)
            {
                platform::logger::clog("[union] ", error.what());
                throw std::runtime_error(tr("tasks.error.union_mesh"));
            }
        };
        task.apply = [&scene, &editor, ids = ids, state, done = std::move(done)] {
            UnionReport report;
            report.name    = tr("union.model_name", {{"name", stemOf(state->sources.front().name)}});
            report.model   = scene.reserveId();
            report.sources = ids;
            report.solids  = state->solids;
            editor.addModel(report.model, report.name, std::move(state->shape), {});
            editor.setForm(report.model, {scene.find(report.model)->shape, state->transform, {}, std::move(state->painted)});
            for (const auto id : ids)
                editor.removeModel(id);
            platform::logger::clog("[union] '", report.name, "': ", ids.size(), " model(s) in ", report.solids, " solid(s)");
            if (done)
                done(report);
        };
        return task;
    }
} // namespace application::tasks
