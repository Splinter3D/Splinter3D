#include "paint_tasks.hpp"

#include "model_names.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/threading/dispatcher.hpp"

#include <algorithm>
#include <utility>

namespace application::tasks
{
    namespace
    {
        using service::Paint;
        using Form    = service::SceneService::Form;
        using Problem = std::optional<std::string>;

        // Up to that many triangles, a stroke shows as soon as the button is released; above, it takes a worker.
        constexpr int kAtOnceTriangles = 262'144;
        // How far from a model what is made from it may be, mm: rounding, and the cracks repaired.
        constexpr double kOnSurface = 0.05;

        geometry::occt::ParallelFor overWorkers()
        {
            return [](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) { platform::threading::Dispatcher::getInstance().parallelFor(first, last, body); };
        }

        // A model's paint once these triangles of it have a colour; `added` are pieces of its own, past the end.
        std::shared_ptr<const Paint> repainted(const Form& form, const std::vector<std::uint32_t>& added, const std::vector<std::uint32_t>& covered, const std::optional<service::Rgb>& colour)
        {
            const auto triangles = static_cast<std::size_t>(form.shape.triangleCount());
            const auto paint     = (form.paint ? *form.paint : Paint(triangles)).grown(added).with(covered, colour);
            return paint.isEmpty() ? nullptr : std::make_shared<const Paint>(paint);
        }

        // A task that changes the form of a model with change(form).
        template <typename Change>
        Task formTask(const service::SceneService& scene, SceneEditor& editor, service::ModelId id, bool isAtOnce, const Change& change)
        {
            const auto  form = std::make_shared<Form>();
            std::string name = nameOf(scene, id);

            Task task;
            task.name      = platform::locale::tr("tasks.name.paint", {{"name", name}});
            task.operation = kPaintOperation;
            task.writes    = {id};
            task.prepare   = [&scene, id, name = std::move(name), form]() -> Problem {
                const auto* model = scene.find(id);
                if (model == nullptr)
                    return platform::locale::tr("tasks.error.model_gone", {{"name", name}});
                *form = {model->shape, model->transform, model->stretch, model->paint}; // handles: cheap
                return std::nullopt;
            };
            if (!isAtOnce)
                task.work = [form, change](TaskContext& /*context*/) {
                    platform::telemetry::annotate("triangles", static_cast<double>(form->shape.triangleCount()));
                    change(*form);
                };
            task.apply = [&editor, id, form, change, isAtOnce] {
                if (isAtOnce)
                    change(*form);
                editor.setForm(id, std::move(*form));
            };
            return task;
        }
    } // namespace

    Task strokeTask(const service::SceneService& scene, SceneEditor& editor, service::ModelId id, std::shared_ptr<const service::Stroke> stroke,
                    const std::optional<service::Rgb>& colour)
    {
        const auto* model = scene.find(id);
        return formTask(scene, editor, id, model == nullptr || model->shape.triangleCount() <= kAtOnceTriangles, [stroke = std::move(stroke), colour](Form& form) {
            if (!stroke->isOf(form.shape))
                return;
            const auto result = stroke->take(overWorkers());
            form.paint        = repainted(form, result.added, result.covered, colour);
            form.shape        = result.shape;
        });
    }

    Task fillTask(const service::SceneService& scene, SceneEditor& editor, service::ModelId id, std::optional<std::uint32_t> triangle, const std::optional<service::Rgb>& colour)
    {
        return formTask(scene, editor, id, !triangle, [triangle, colour](Form& form) {
            const auto triangles = static_cast<std::size_t>(form.shape.triangleCount());
            if (!triangle)
                form.paint = colour ? std::make_shared<const Paint>(triangles, *colour) : nullptr;
            else if (*triangle < triangles && !form.shape.mesh().IsNull())
                form.paint = repainted(form, {}, geometry::paint::surfaceAround(form.shape, *triangle, geometry::paint::kEdgeAngle, overWorkers()), colour);
        });
    }

    void PaintTransfer::add(const service::SceneService::Model& model)
    {
        const auto overall = model.paint ? model.paint->overall() : std::nullopt;
        isAll_             = isAll_ && overall.has_value();
        if (!rest_)
            rest_ = overall;
        if (model.paint && !model.shape.mesh().IsNull())
            sources_.push_back({model.shape, nullptr, service::placementOf(model.transform), model.paint});
    }

    bool PaintTransfer::isBlank() const noexcept
    {
        return sources_.empty();
    }

    void PaintTransfer::prepare(const geometry::occt::ParallelFor& parallelFor)
    {
        for (Source& source : sources_)
            source.index = service::MeshPickIndex::build(source.shape, parallelFor);
    }

    std::shared_ptr<const Paint> PaintTransfer::onto(std::size_t count, const std::function<geometry::paint::Spot(std::size_t)>& spot, const geometry::occt::ParallelFor& parallelFor) const
    {
        Paint paint(count);
        for (const Source& source : sources_)
        {
            if (source.index == nullptr)
                continue;
            const auto back    = inverse(source.placement.rotation);
            const auto nearest = geometry::paint::nearestTriangles(
                *source.index, count,
                [&](std::size_t i) {
                    const auto [at, normal] = spot(i);
                    return geometry::paint::Spot{back * (at - source.placement.move), back * normal};
                },
                kOnSurface, parallelFor);
            paint = paint.over(source.paint->following(nearest));
        }
        if (isAll_ && rest_)
            paint = paint.over(Paint(count, *rest_));
        return paint.isEmpty() ? nullptr : std::make_shared<const Paint>(std::move(paint));
    }
} // namespace application::tasks
