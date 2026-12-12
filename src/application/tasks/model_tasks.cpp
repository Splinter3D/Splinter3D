#include "model_tasks.hpp"

#include "geometry/occt/path.hpp"
#include "platform/benchmark/benchmark.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/logger/logger.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/threading/dispatcher.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace application::tasks
{
    namespace
    {
        // Why a task cannot go on, if it cannot (what prepare() returns).
        using Problem = std::optional<std::string>;

        constexpr const char* kImportOperation      = "model.import";
        constexpr const char* kLargeImportOperation = "model.import.large";
        constexpr const char* kExportOperation      = "model.export";
        constexpr const char* kConvertOperation     = "model.convert";
        constexpr const char* kPrecisionOperation   = "model.precision";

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

        // The input size telemetry compares costs by (sent only if the user
        // opted in). Call it from a task's work: it runs inside the task's
        // Dispatcher run, whose sample collects the annotation.
        void annotateTriangles(const geometry::occt::Shape& shape)
        {
            platform::telemetry::annotate("triangles", static_cast<double>(shape.triangleCount()));
        }

        void annotateTriangles(const std::vector<service::SceneService::Model>& models)
        {
            const double triangles = std::accumulate(models.begin(), models.end(), 0.0, [](double sum, const auto& model) {
                return sum + static_cast<double>(model.shape.triangleCount());
            });
            platform::telemetry::annotate("triangles", triangles);
        }

        // Fails the task if the model went away before its turn came.
        std::function<std::optional<std::string>()> requireModel(const service::SceneService& scene,
                                                                 service::ModelId             id,
                                                                 std::string                  name)
        {
            return [&scene, id, name = std::move(name)] {
                if (scene.find(id) == nullptr)
                    return Problem(platform::locale::tr("tasks.error.model_gone", {{"name", name}}));
                return Problem();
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
            annotateTriangles(result->shape);
        };
        task.discard = [&scene, id] { scene.releaseId(id); };
        // Init-captures: a const string captured as is is a const member, which
        // the closure's move would copy (and could throw).
        task.apply = [&editor, id, modelName = baseName, path, result] {
            platform::logger::clog("[scene] imported '", modelName, "' from ", geometry::occt::toUtf8(path), " (",
                                   result->report, ")");
            editor.addModel(id, modelName, std::move(result->shape), result->report.time.value_or(platform::benchmark::Duration::zero()));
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
        task.prepare = [&scene, reads = task.reads, snapshot] {
            snapshot->clear();
            for (const auto& model : scene.models())
                if (std::ranges::find(reads, model.id) != reads.end())
                {
                    snapshot->push_back(model);
                    snapshot->back().brep.reset(); // not needed, and must not outlive the model
                }
            // cppcheck-suppress knownConditionTrueFalse ; filled just above, cppcheck misreads the const handle
            if (snapshot->empty())
                return Problem(platform::locale::tr("tasks.error.no_model"));
            return Problem();
        };
        // The file is written beside path in the background, and only
        // replaces it in apply(): a cancel, even after the writing, leaves
        // path as it was.
        const auto temporary = std::make_shared<std::optional<std::filesystem::path>>();
        task.work            = [target = path, snapshot, temporary](TaskContext& context) {
            annotateTriangles(*snapshot);
            *temporary = service::writeSTLTemporary(*snapshot, target, context.progressRange());
            if (*temporary)
                return;
            if (context.cancelled())
                throw std::runtime_error(platform::locale::tr("tasks.error.export_cancelled"));
            throw std::runtime_error(platform::locale::tr("tasks.error.export_failed", {{"path", geometry::occt::toUtf8(target)}}));
        };
        task.apply = [target = path, temporary] {
            const auto written = std::exchange(*temporary, std::nullopt);
            if (!written || !service::commitSTLTemporary(*written, target))
                throw std::runtime_error(platform::locale::tr("tasks.error.export_failed", {{"path", geometry::occt::toUtf8(target)}}));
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
        task.prepare   = [&scene, id, modelName = name, mesh] {
            const auto* model = scene.find(id);
            if (model == nullptr)
                return Problem(platform::locale::tr("tasks.error.model_gone", {{"name", modelName}}));
            *mesh = model->shape; // a handle copy: the triangulation is shared, not copied
            return Problem();
        };
        task.work = [mesh, result](TaskContext& context) {
            annotateTriangles(*mesh);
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
        task.prepare   = [&scene, id, modelName = name, shape] {
            const auto* model = scene.find(id);
            if (model == nullptr)
                return Problem(platform::locale::tr("tasks.error.model_gone", {{"name", modelName}}));
            *shape = model->shape; // a handle copy
            return Problem();
        };
        task.work = [shape, result, precision](TaskContext&) {
            annotateTriangles(*shape);
            if (shape->precision() && shape->precision() != precision)
                *result = geometry::occt::Shape::withPrecision(
                    *shape, precision, [](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) {
                        platform::threading::Dispatcher::getInstance().parallelFor(first, last, body);
                    });
        };
        task.apply = [&editor, id, result] {
            if (*result)
                editor.setShape(id, std::move(**result));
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
        return [&scene, id, name = nameOf(scene, id)] {
            if (scene.find(id) == nullptr)
                return Problem(platform::locale::tr("tasks.error.model_gone", {{"name", name}}));
            if (scene.brep(id) == nullptr)
                return Problem(platform::locale::tr("tasks.error.model_not_converted", {{"name", name}}));
            return Problem();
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
