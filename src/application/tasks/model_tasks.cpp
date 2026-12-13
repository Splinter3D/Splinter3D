#include "model_tasks.hpp"

#include "geometry/occt/path.hpp"
#include "platform/benchmark/benchmark.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/logger/logger.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/threading/dispatcher.hpp"

#include <algorithm>
#include <cstdint>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace application::tasks
{
    namespace
    {
        constexpr const char* kImportOperation      = "model.import";
        constexpr const char* kLargeImportOperation = "model.import.large";
        constexpr const char* kExportOperation      = "model.export";
        constexpr const char* kConvertOperation     = "model.convert";
        constexpr const char* kPrecisionOperation   = "model.precision";
        constexpr const char* kCutOperation         = "model.cut";

        // Every model, plus those earlier imports will add: a task on "the
        // whole scene" must come after them.
        std::vector<service::ModelId> wholeScene(const service::SceneService& scene)
        {
            std::vector<service::ModelId> ids      = scene.ids();
            const auto&                   reserved = scene.reservedIds();
            ids.insert(ids.end(), reserved.begin(), reserved.end());
            return ids;
        }

        std::string nameOf(const service::SceneService& scene, service::ModelId id)
        {
            if (const auto* model = scene.find(id))
                return model->name;
            const std::string pending = scene.reservedName(id); // still being imported
            return pending.empty() ? platform::locale::tr("tasks.model_fallback") : pending;
        }

        // Fails the task if the model went away before its turn came.
        std::function<std::optional<std::string>()> requireModel(const service::SceneService& scene,
                                                                 service::ModelId             id,
                                                                 std::string                  name)
        {
            return [&scene, id, name = std::move(name)]() -> std::optional<std::string> {
                if (scene.find(id) == nullptr)
                    return platform::locale::tr("tasks.error.model_gone", {{"name", name}});
                return std::nullopt;
            };
        }
    } // namespace

    std::string importOperation(std::uintmax_t bytes)
    {
        return bytes >= kLargeImportBytes ? kLargeImportOperation : kImportOperation;
    }

    Task importTask(service::SceneService&           scene,
                    SceneEditor&                     editor,
                    std::filesystem::path            path,
                    geometry::occt::Shape::Precision precision)
    {
        struct Result
        {
            geometry::occt::Shape       shape;
            platform::benchmark::Report report{};
        };

        const std::string      baseName = geometry::occt::toUtf8(path.filename());
        const service::ModelId id       = scene.reserveId(baseName);
        const auto             result   = std::make_shared<Result>();

        Task task;
        task.name = platform::locale::tr("tasks.name.import", {{"name", baseName}});
        std::error_code ec;
        const auto      bytes = std::filesystem::file_size(path, ec);
        task.operation        = importOperation(ec ? 0 : bytes);
        task.writes           = {id};
        task.work             = [path, result, precision, bytes = ec ? std::optional<std::uintmax_t>{} : std::optional{bytes}](
                                    TaskContext& context) {
            std::optional<platform::benchmark::Report> report;
            result->shape  = platform::benchmark::measure(&report, platform::benchmark::Metrics::NOFPS,
                                                          [&] {
                                                             return geometry::occt::Shape::fromSTL(
                                                                 path, context.progressRange(),
                                                                 [](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) {
                                                                     platform::threading::Dispatcher::getInstance().parallelFor(first, last, body);
                                                                 },
                                                                 precision);
                                                          });
            result->report = report.value_or(platform::benchmark::Report{});
            // Input sizes for telemetry (sent only if the user opted in): this runs inside the import's Dispatcher run.
            if (bytes)
                platform::telemetry::annotate("file_bytes", static_cast<double>(*bytes));
            platform::telemetry::annotate("triangles", static_cast<double>(result->shape.triangleCount()));
        };
        task.discard = [&scene, id] { scene.releaseId(id); };
        task.apply   = [&editor, id, baseName, path, result] {
            platform::logger::clog("[scene] imported '", baseName, "' from ", geometry::occt::toUtf8(path), " (",
                                   result->report, ")");
            editor.addModel(id, baseName, std::move(result->shape), result->report.time.value_or(platform::benchmark::Duration::zero()));
        };
        return task;
    }

    Task exportTask(const service::SceneService& scene, const std::filesystem::path& path)
    {
        const auto snapshot = std::make_shared<std::vector<service::SceneService::Model>>();

        Task task;
        task.name      = platform::locale::tr("tasks.name.export", {{"name", geometry::occt::toUtf8(path.filename())}});
        task.operation = kExportOperation;
        task.reads     = wholeScene(scene);
        // Only the models asked for: one added by a later task is not part of this export.
        task.prepare = [&scene, reads = task.reads, snapshot]() -> std::optional<std::string> {
            snapshot->clear();
            for (const auto& model : scene.models())
                if (std::ranges::find(reads, model.id) != reads.end())
                {
                    snapshot->push_back(model);
                    snapshot->back().brep.reset(); // not needed, and must not outlive the model
                }
            // cppcheck-suppress knownConditionTrueFalse ; filled just above, cppcheck misreads the const handle
            if (snapshot->empty())
                return platform::locale::tr("tasks.error.no_model");
            return std::nullopt;
        };
        // The file is written beside path in the background, and only
        // replaces it in apply(): a cancel, even after the writing, leaves
        // path as it was.
        const auto temporary = std::make_shared<std::optional<std::filesystem::path>>();
        task.work            = [path, snapshot, temporary](TaskContext& context) {
            *temporary = service::writeSTLTemporary(*snapshot, path, context.progressRange());
            if (*temporary)
                return;
            if (context.cancelled())
                throw std::runtime_error(platform::locale::tr("tasks.error.export_cancelled"));
            throw std::runtime_error(platform::locale::tr("tasks.error.export_failed", {{"path", geometry::occt::toUtf8(path)}}));
        };
        task.apply = [path, temporary] {
            const auto written = std::exchange(*temporary, std::nullopt);
            if (!written || !service::commitSTLTemporary(*written, path))
                throw std::runtime_error(platform::locale::tr("tasks.error.export_failed", {{"path", geometry::occt::toUtf8(path)}}));
        };
        task.discard = [temporary] {
            if (*temporary)
            {
                std::error_code ec;
                std::filesystem::remove(**temporary, ec);
            }
        };
        return task;
    }

    Task moveTask(const service::SceneService&     scene,
                  SceneEditor&                     editor,
                  service::ModelId                 id,
                  const geometry::occt::Transform& transform)
    {
        const std::string name = nameOf(scene, id);

        Task task;
        task.name    = platform::locale::tr("tasks.name.move", {{"name", name}});
        task.writes  = {id};
        task.prepare = requireModel(scene, id, name);
        task.apply   = [&editor, id, transform] { editor.setTransform(id, transform); };
        return task;
    }

    Task removeTask(const service::SceneService& scene, SceneEditor& editor, service::ModelId id)
    {
        const std::string name = nameOf(scene, id);

        Task task;
        task.name    = platform::locale::tr("tasks.name.remove", {{"name", name}});
        task.writes  = {id};
        task.prepare = requireModel(scene, id, name);
        task.apply   = [&editor, id] { editor.removeModel(id); };
        return task;
    }

    Task clearTask(const service::SceneService& scene, SceneEditor& editor)
    {
        Task task;
        task.name   = platform::locale::tr("tasks.name.clear");
        task.writes = wholeScene(scene);
        task.apply  = [&editor] { editor.clear(); };
        return task;
    }

    Task convertTask(const service::SceneService& scene, SceneEditor& editor, service::ModelId id)
    {
        const std::string name   = nameOf(scene, id);
        const auto        mesh   = std::make_shared<geometry::occt::Shape>();
        const auto        result = std::make_shared<geometry::occt::Shape>();

        Task task;
        task.name      = platform::locale::tr("tasks.name.convert", {{"name", name}});
        task.operation = kConvertOperation;
        task.reads     = {id};
        task.writes    = {brepResource(id)};
        task.prepare   = [&scene, id, name, mesh]() -> std::optional<std::string> {
            const auto* model = scene.find(id);
            if (model == nullptr)
                return platform::locale::tr("tasks.error.model_gone", {{"name", name}});
            *mesh = model->shape; // a handle copy: the triangulation is shared, not copied
            return std::nullopt;
        };
        task.work = [mesh, result](TaskContext& context) {
            *result = mesh->mesh().IsNull() ? *mesh // already a B-Rep (e.g. a cut's result)
                                            : geometry::occt::Shape::toBRep(*mesh, context.progressRange());
        };
        task.apply = [&scene, &editor, id, result] {
            if (scene.find(id) != nullptr)
                editor.setBRep(id, std::move(*result));
            else // removed while converting
                service::releaseInBackground(std::move(*result));
        };
        task.discard = [result] { service::releaseInBackground(std::move(*result)); };
        return task;
    }

    Task precisionTask(const service::SceneService&     scene,
                       SceneEditor&                     editor,
                       service::ModelId                 id,
                       geometry::occt::Shape::Precision precision)
    {
        const std::string name   = nameOf(scene, id);
        const auto        shape  = std::make_shared<geometry::occt::Shape>();
        const auto        result = std::make_shared<std::optional<geometry::occt::Shape>>();

        Task task;
        task.name      = platform::locale::tr(precision == geometry::occt::Shape::Precision::Double ? "tasks.name.precision_double"
                                                                                                    : "tasks.name.precision_single",
                                              {{"name", name}});
        task.operation = kPrecisionOperation;
        task.writes    = {id};
        task.prepare   = [&scene, id, name, shape]() -> std::optional<std::string> {
            const auto* model = scene.find(id);
            if (model == nullptr)
                return platform::locale::tr("tasks.error.model_gone", {{"name", name}});
            *shape = model->shape; // a handle copy
            return std::nullopt;
        };
        task.work = [shape, result, precision](TaskContext&) {
            if (shape->precision() && shape->precision() != precision)
                *result = geometry::occt::Shape::withPrecision(*shape, precision);
        };
        task.apply = [&editor, id, result] {
            if (*result)
                editor.setShape(id, std::move(**result));
        };
        return task;
    }

    Task cutTask(service::SceneService&           scene,
                 SceneEditor&                     editor,
                 service::ModelId                 id,
                 const geometry::occt::Transform& planeTransform,
                 geometry::occt::Shape::CutMode   mode)
    {
        const std::string name = nameOf(scene, id);
        const auto        brep = std::make_shared<geometry::occt::Shape>();

        struct CutResult
        {
            geometry::occt::Shape         negative;
            geometry::occt::Shape         positive;
            geometry::occt::Transform     modelTransform;
            platform::benchmark::Duration loadDuration{};
        };

        const auto             result   = std::make_shared<CutResult>();
        const auto             plane    = std::make_shared<gp_Pln>();
        const service::ModelId secondId = mode == geometry::occt::Shape::CutMode::KeepBoth
                                              ? scene.reserveId(service::SceneService::baseName(name))
                                              : 0;

        Task task;
        task.name      = platform::locale::tr("tasks.name.cut", {{"name", name}});
        task.operation = kCutOperation;
        task.reads     = {brepResource(id)};
        task.writes    = {id};
        if (secondId != 0)
            task.writes.push_back(secondId);
        task.prepare = [&scene, id, name, brep, plane, planeTransform, result]() -> std::optional<std::string> {
            const auto* model = scene.find(id);
            if (model == nullptr)
                return platform::locale::tr("tasks.error.model_gone", {{"name", name}});
            if (!model->brep)
                return platform::locale::tr("tasks.error.model_not_converted", {{"name", name}});
            *brep                  = *model->brep;
            result->modelTransform = model->transform;
            result->loadDuration   = model->loadDuration;

            const gp_Trsf planeInModel = service::toTrsf(model->transform).Inverted() *
                                         geometry::occt::toTrsf(planeTransform);
            gp_Pnt        origin(0, 0, 0);
            origin.Transform(planeInModel);
            gp_Dir normal(0, 0, 1);
            normal.Transform(planeInModel);
            *plane = gp_Pln(origin, normal);
            return std::nullopt;
        };
        task.work = [brep, result, plane, mode](TaskContext& context) {
            if (mode == geometry::occt::Shape::CutMode::KeepBoth)
            {
                auto halves      = geometry::occt::Shape::cutBoth(*brep, *plane, context.progressRange());
                result->negative = std::move(halves.first);
                result->positive = std::move(halves.second);
                return;
            }
            result->negative = geometry::occt::Shape::cut(*brep, *plane, mode, context.progressRange());
        };
        task.apply = [&scene, &editor, id, secondId, name, mode, result] {
            if (mode == geometry::occt::Shape::CutMode::KeepBoth)
            {
                geometry::occt::Shape& kept = result->negative.isNull() ? result->positive : result->negative;
                geometry::occt::Shape& additional =
                    result->negative.isNull() ? result->negative : result->positive;
                editor.setShape(id, kept);
                editor.setBRep(id, kept);
                if (additional.isNull())
                {
                    scene.releaseId(secondId);
                    return;
                }
                editor.addModel(secondId, service::SceneService::baseName(name), additional,
                                result->loadDuration);
                editor.setBRep(secondId, additional);
                editor.setTransform(secondId, result->modelTransform);
                return;
            }
            editor.setShape(id, result->negative);
            editor.setBRep(id, result->negative);
        };
        task.discard = [&scene, secondId, result] {
            if (secondId != 0)
                scene.releaseId(secondId);
            service::releaseInBackground(std::move(result->negative));
            service::releaseInBackground(std::move(result->positive));
        };
        return task;
    }

    std::optional<TaskId> submitConversion(TaskManager&                 tasks,
                                           const service::SceneService& scene,
                                           SceneEditor&                 editor,
                                           service::ModelId             id)
    {
        if (!needsConversion(tasks, scene, id))
            return std::nullopt;
        return tasks.submit(convertTask(scene, editor, id));
    }

    bool needsConversion(const TaskManager& tasks, const service::SceneService& scene, service::ModelId id)
    {
        return scene.brep(id) == nullptr && !tasks.hasPending(kConvertOperation, brepResource(id));
    }

    std::function<std::optional<std::string>()> requireBRep(const service::SceneService& scene, service::ModelId id)
    {
        return [&scene, id, name = nameOf(scene, id)]() -> std::optional<std::string> {
            if (scene.find(id) == nullptr)
                return platform::locale::tr("tasks.error.model_gone", {{"name", name}});
            if (scene.brep(id) == nullptr)
                return platform::locale::tr("tasks.error.model_not_converted", {{"name", name}});
            return std::nullopt;
        };
    }

    std::vector<TaskId> submitWithBRep(TaskManager&                         tasks,
                                       const service::SceneService&         scene,
                                       SceneEditor&                         editor,
                                       const std::vector<service::ModelId>& models,
                                       Task                                 operation)
    {
        std::vector<TaskId> submitted;
        for (const auto id : models)
        {
            if (const auto conversion = submitConversion(tasks, scene, editor, id))
                submitted.push_back(*conversion);
            operation.reads.push_back(brepResource(id)); // after the conversion, whichever it is
        }
        submitted.push_back(tasks.submit(std::move(operation)));
        return submitted;
    }
} // namespace application::tasks
