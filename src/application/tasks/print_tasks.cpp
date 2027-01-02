#include "print_tasks.hpp"

#include "application/tasks/section_monitor.hpp"
#include "geometry/occt/path.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/threading/dispatcher.hpp"
#include "platform/threading/loop_team.hpp"

#include <algorithm>
#include <fstream>
#include <memory>
#include <numeric>
#include <optional>
#include <ostream>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace application::tasks
{
    namespace
    {
        using platform::locale::tr;

        constexpr double kGap = 5.0; // mm between what was not put there by the user

        struct Print
        {
            std::vector<service::SceneService::Model> models;
            std::vector<service::PrintPlate>          plates;
            std::vector<std::filesystem::path>        files;
            std::vector<std::filesystem::path>        temporaries; // written, and not renamed to files yet
            std::optional<service::PrintEstimate>     estimate;
        };

        // Writes the plate of that number.
        using PlateWriter = std::function<void(std::ostream& out, std::size_t plate, const geometry::section::Monitor& monitor)>;

        std::runtime_error failedToWrite(const std::filesystem::path& file)
        {
            return std::runtime_error(tr("tasks.error.export_failed", {{"path", geometry::occt::toUtf8(file)}}));
        }

        void overWorkers(std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body)
        {
            platform::threading::Dispatcher::getInstance().parallelFor(first, last, body);
        }

        void annotateSize(const std::vector<service::SceneService::Model>& models)
        {
            platform::telemetry::annotate("triangles", std::accumulate(models.begin(), models.end(), 0.0, [](double sum, const auto& model) { return sum + static_cast<double>(model.shape.triangleCount()); }));
        }

        // body(plate, monitor) for each of them, on the task's threads.
        void forPlates(std::size_t plates, TaskContext& context, const std::function<void(std::size_t, const geometry::section::Monitor&)>& body)
        {
            platform::threading::LoopTeam::run(platform::threading::Dispatcher::getInstance(), [&](platform::threading::LoopTeam& team) {
                const auto monitor = monitorOf(context, team);
                for (std::size_t i = 0; i < plates; ++i)
                    body(i, monitor.part(static_cast<double>(i) / static_cast<double>(plates), static_cast<double>(i + 1) / static_cast<double>(plates)));
            });
        }

        // Writes each plate beside where it goes.
        void write(Print& state, TaskContext& context, const PlateWriter& writePlate)
        {
            std::error_code ec;
            if (state.files.front().has_parent_path())
                std::filesystem::create_directories(state.files.front().parent_path(), ec); // if it fails, so does writing below
            forPlates(state.files.size(), context, [&](std::size_t i, const geometry::section::Monitor& monitor) {
                auto temporary = state.files[i];
                temporary += "." + std::to_string(std::random_device{}()) + ".tmp";
                state.temporaries.push_back(temporary);
                std::ofstream out(temporary, std::ios::binary);
                writePlate(out, i, monitor);
                out.close();
                if (!out)
                    throw failedToWrite(state.files[i]);
            });
        }

        // The files take the place of those there were.
        void commit(Print& state)
        {
            for (std::size_t i = 0; i < state.files.size(); ++i)
                if (!service::commitSTLTemporary(std::exchange(state.temporaries[i], {}), state.files[i]))
                    throw failedToWrite(state.files[i]);
        }

        void dropTemporaries(const Print& state)
        {
            for (const auto& temporary : state.temporaries)
                if (std::error_code ec; !temporary.empty())
                    std::filesystem::remove(temporary, ec);
        }

        // What can't be sliced, in the user's language.
        std::string explained(const service::SliceError& error)
        {
            return tr(error.reason() == service::SliceError::Reason::LayerTooHigh ? "tasks.error.slice_layer" : "tasks.error.slice_size");
        }

        // The files of printTask().
        void writePrint(Print& state, const service::PrintSettings& settings, const std::filesystem::path& file, TaskContext& context)
        {
            try
            {
                write(state, context, [&](std::ostream& out, std::size_t i, const geometry::section::Monitor& monitor) {
                    if (settings.slicer != service::Slicer::Splinter3D)
                    {
                        service::writePrintFile(out, state.models, state.plates[i], settings, monitor);
                        return;
                    }
                    if (!state.estimate)
                        state.estimate.emplace();
                    state.estimate->add(service::writeGcode(out, service::slicePlate(state.models, state.plates[i], settings, monitor), settings));
                });
            }
            catch (const std::length_error&)
            {
                throw std::runtime_error(tr("tasks.error.print_too_large", {{"path", geometry::occt::toUtf8(file)}}));
            }
            catch (const service::SliceError& error)
            {
                throw std::runtime_error(explained(error));
            }
        }

        // Copies of these models; nothing if one is gone.
        std::vector<service::SceneService::Model> copiesOf(const service::SceneService& scene, const std::vector<service::ModelId>& ids)
        {
            std::vector<service::SceneService::Model> models;
            for (const auto id : ids)
            {
                const auto* model = scene.find(id);
                if (model == nullptr)
                    return {};
                models.push_back(*model);
                models.back().brep.reset(); // not needed, and must not outlive the model
            }
            return models;
        }

        std::string nameOf(const std::vector<service::SceneService::Model>& models)
        {
            return models.size() == 1 ? models.front().name : tr("tasks.name.slice_many", {{"count", std::to_string(models.size())}});
        }

        std::vector<service::Box3> boxesOf(const std::vector<service::SceneService::Model>& models)
        {
            std::vector<service::Box3> boxes(models.size());
            std::ranges::transform(models, boxes.begin(), [](const auto& model) { return service::boxAround(model.shape, service::placementOf(model.transform), overWorkers); });
            return boxes;
        }

        std::vector<service::PrintPlate> platesOf(const std::vector<service::Box3>& boxes, const service::PrintSettings& settings)
        {
            return service::platesFor(boxes, settings.volume, kGap + (settings.brim ? 2.0 * service::kBrimWidth : 0.0));
        }
    } // namespace

    std::vector<service::PrintPlate> printPlates(const service::SceneService& scene, const std::vector<service::ModelId>& ids, const service::PrintSettings& settings)
    {
        return platesOf(boxesOf(copiesOf(scene, ids)), settings);
    }

    std::vector<std::filesystem::path> plateFiles(const std::filesystem::path& file, std::size_t plates)
    {
        if (plates <= 1)
            return {file};
        std::vector<std::filesystem::path> files;
        const std::string                  stem = geometry::occt::toUtf8(file.stem());
        for (std::size_t i = 1; i <= plates; ++i)
        {
            const std::string name = tr("print.plate_file", {{"name", stem}, {"number", std::to_string(i)}}) + geometry::occt::toUtf8(file.extension());
            files.push_back(file.parent_path() / std::filesystem::path(std::u8string(name.begin(), name.end())));
        }
        return files;
    }

    Task printTask(const service::SceneService& scene, const std::vector<service::ModelId>& ids, const service::PrintSettings& settings,
                   const std::filesystem::path& file, std::function<void(const PrintReport&)> done)
    {
        const auto state = std::make_shared<Print>();

        Task task;
        task.name      = tr("tasks.name.print", {{"name", geometry::occt::toUtf8(file.filename())}});
        task.operation = kPrintOperation;
        task.reads     = ids;
        task.prepare   = [&scene, ids = ids, settings = settings, file = file, state]() -> std::optional<std::string> {
            *state        = {};
            state->models = copiesOf(scene, ids);
            if (state->models.empty())
                return tr("tasks.error.no_model");
            state->plates = platesOf(boxesOf(state->models), settings);
            state->files  = plateFiles(file, state->plates.size());
            return std::nullopt;
        };
        task.work = [state, settings = settings, file = file](TaskContext& context) {
            annotateSize(state->models);
            writePrint(*state, settings, file, context);
        };
        task.apply = [state, done = std::move(done)] {
            commit(*state);
            if (done)
                done({state->files, state->models.size(), state->estimate});
        };
        task.discard = [state] { dropTemporaries(*state); };
        return task;
    }

    Task sliceTask(const service::SceneService& scene, const std::vector<service::ModelId>& ids, const service::PrintSettings& settings,
                   const SliceCallback& done)
    {
        const auto state = std::make_shared<service::SlicedPrint>();
        const auto why   = std::make_shared<std::string>();

        Task task;
        task.name      = tr("tasks.name.slice", {{"name", nameOf(copiesOf(scene, ids))}});
        task.operation = kSliceOperation;
        task.reads     = ids;
        task.prepare   = [&scene, ids = ids, settings = settings, state, why]() -> std::optional<std::string> {
            *state          = {};
            state->settings = settings;
            state->models   = copiesOf(scene, ids);
            if (state->models.empty())
                return *why = tr("tasks.error.no_model");
            const auto boxes = boxesOf(state->models);
            for (auto& items : platesOf(boxes, settings))
                state->plates.emplace_back().items = std::move(items);
            service::Box3 all;
            for (const auto& box : boxes)
                all.add(box);
            state->origin = service::plateOrigin(all, settings.volume);
            return std::nullopt;
        };
        task.work = [state, why](TaskContext& context) {
            annotateSize(state->models);
            try
            {
                forPlates(state->plates.size(), context, [&](std::size_t i, const geometry::section::Monitor& monitor) {
                    constexpr double kSlicing = 0.85; // of the time; the rest is for how it looks
                    auto&            plate    = state->plates[i];
                    std::ostream     nowhere(nullptr);
                    plate.layers   = service::slicePlate(state->models, plate.items, state->settings, monitor.part(0.0, kSlicing));
                    plate.estimate = service::writeGcode(nowhere, plate.layers, state->settings);
                    plate.looks    = service::meshesOf(plate.layers, plate.items.size(), state->settings.layer, service::kMostLinePoints / state->plates.size(), monitor.part(kSlicing, 1.0));
                });
            }
            catch (const service::SliceError& error)
            {
                *why = explained(error);
                throw std::runtime_error(*why);
            }
        };
        task.apply   = [state, done] { done(state, {}); };
        task.discard = [done, why] { done(nullptr, *why); };
        return task;
    }

    Task gcodeTask(std::shared_ptr<const service::SlicedPrint> print, const std::filesystem::path& file, std::function<void(const PrintReport&)> done)
    {
        const auto state = std::make_shared<Print>();
        state->files     = plateFiles(file, print->plates.size());

        Task task;
        task.name      = tr("tasks.name.print", {{"name", geometry::occt::toUtf8(file.filename())}});
        task.operation = kPrintOperation;
        task.work      = [state, print](TaskContext& context) {
            state->temporaries.clear();
            write(*state, context, [&](std::ostream& out, std::size_t i, const geometry::section::Monitor& /*monitor*/) { service::writeGcode(out, print->plates[i].layers, print->settings); });
        };
        task.apply = [state, print, done = std::move(done)] {
            commit(*state);
            if (done)
                done({state->files, print->models.size(), print->estimate()});
        };
        task.discard = [state] { dropTemporaries(*state); };
        return task;
    }
} // namespace application::tasks
