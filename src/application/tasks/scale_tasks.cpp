#include "scale_tasks.hpp"

#include "model_names.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/threading/dispatcher.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>

namespace application::tasks
{
    namespace
    {
        geometry::occt::ParallelFor overWorkers()
        {
            return [](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) { platform::threading::Dispatcher::getInstance().parallelFor(first, last, body); };
        }

        service::Box3 boxOf(const service::SceneService::Model& model)
        {
            return service::boxAround(model.shape, service::placementOf(model.transform), overWorkers());
        }
    } // namespace

    std::optional<service::Box3> boxAround(const service::SceneService& scene, const std::vector<service::ModelId>& models)
    {
        service::Box3 all;
        for (const auto id : models)
            if (const auto* model = scene.find(id))
                all.add(boxOf(*model));
        return all.empty() ? std::nullopt : std::optional(all);
    }

    double scaleOf(const service::SceneService::Model& model)
    {
        return std::cbrt(std::abs(model.stretch.volume()));
    }

    Task mirrorTask(const service::SceneService& scene, SceneEditor& editor, const std::vector<service::ModelId>& models, std::size_t axis, Scaled done)
    {
        const auto across = service::axisVector(axis);
        Task       task   = scaleTask(scene, editor, models, {1.0 - 2.0 * across.x, 1.0 - 2.0 * across.y, 1.0 - 2.0 * across.z}, std::move(done));
        task.name         = models.size() == 1 ? platform::locale::tr("tasks.name.mirror", {{"name", nameOf(scene, models.front())}})
                                               : platform::locale::tr("tasks.name.mirror_many", {{"count", std::to_string(models.size())}});
        return task;
    }

    Task scaleTask(const service::SceneService& scene, SceneEditor& editor, const std::vector<service::ModelId>& models, const service::Vec3& factors, Scaled done)
    {
        struct Scaling
        {
            service::ModelId            id = 0;
            service::SceneService::Form form;
            service::Linear             how;
        };

        const auto scalings = std::make_shared<std::vector<Scaling>>();

        Task task;
        task.name      = models.size() == 1 ? platform::locale::tr("tasks.name.scale", {{"name", nameOf(scene, models.front())}})
                                            : platform::locale::tr("tasks.name.scale_many", {{"count", std::to_string(models.size())}});
        task.operation = kScaleOperation;
        task.writes    = models;
        task.prepare   = [&scene, models = models, scalings]() -> std::optional<std::string> {
            scalings->clear();
            for (const auto id : models)
                if (const auto* model = scene.find(id)) // shapes are handles: cheap
                    scalings->push_back({id, {model->shape, model->transform, model->stretch, model->paint}, {}});
            // cppcheck-suppress knownConditionTrueFalse ; filled just above
            if (scalings->empty())
                return platform::locale::tr("tasks.error.no_model");
            return std::nullopt;
        };
        task.work = [scalings, factors](TaskContext& context) {
            const auto    parallel = overWorkers();
            service::Box3 all;
            double        triangles = 0.0;
            for (const auto& [id, form, how] : *scalings)
            {
                all.add(service::boxAround(form.shape, service::placementOf(form.transform), parallel));
                triangles += form.shape.triangleCount();
            }
            platform::telemetry::annotate("triangles", triangles);
            const service::Vec3 foot{all.center().x, all.center().y, factors.z > 0.0 ? all.min.z : all.center().z}; // what stays where it is
            double              scaled = 0.0;
            for (auto& [id, form, how] : *scalings)
            {
                const auto placement = service::placementOf(form.transform);
                const auto from      = placement.move - foot;
                how                  = service::scaling(factors, placement.rotation);
                form.shape           = service::stretched(form.shape, how, parallel);
                form.stretch         = how.after(form.stretch);
                form.transform.moveX = foot.x + from.x * factors.x;
                form.transform.moveY = foot.y + from.y * factors.y;
                form.transform.moveZ = foot.z + from.z * factors.z;
                context.setProgress(++scaled / static_cast<double>(scalings->size()));
            }
        };
        task.apply = [&editor, scalings, done = std::move(done)] {
            for (auto& [id, form, how] : *scalings)
            {
                editor.setForm(id, std::move(form));
                if (done)
                    done(id, how);
            }
        };
        return task;
    }
} // namespace application::tasks
