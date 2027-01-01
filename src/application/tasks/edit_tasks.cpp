#include "edit_tasks.hpp"

#include "application/tasks/model_names.hpp"
#include "application/tasks/paint_tasks.hpp"
#include "application/tasks/section_monitor.hpp"
#include "application/tasks/section_tasks.hpp"
#include "geometry/section/error.hpp"
#include "geometry/section/face_fit.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/parallel.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/logger/logger.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/threading/dispatcher.hpp"
#include "platform/threading/loop_team.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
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
        using Problem       = std::optional<std::string>;
        using MeshPrecision = geometry::occt::Shape::Precision;
        using service::ModelId;
        using service::SurfacePoint;
        using service::Vec3;

        // As for splitting: small ones would teach the Dispatcher to give big ones a single worker.
        constexpr const char* kEditOperation      = "model.edit";
        constexpr const char* kLargeEditOperation = "model.edit.large";

        // A model being edited.
        struct Item
        {
            ModelId                     id = 0;
            std::string                 name;
            service::SceneService::Form form;
            section::Placement          placement; // as it was
            PaintTransfer               paint;     // of what it is made from
        };

        struct Added
        {
            std::string               name;
            geometry::occt::Shape     shape;
            geometry::occt::Transform transform;
        };

        // What the steps of an edit share.
        struct Edit
        {
            std::vector<Item>    items;
            std::vector<Added>   added;
            std::vector<ModelId> removed;
            std::string          problem;
        };

        using Work = std::function<void(Edit&, const section::Monitor&)>;

        // What the user is told.
        [[noreturn]] void fail(const char* key, const std::string& name = {})
        {
            throw std::runtime_error(tr(key, {{"name", name}}));
        }

        void move(section::Mesh& mesh, const section::Placement& how, const section::Monitor& monitor)
        {
            section::forEachItem(monitor, mesh.vertices.size(), [&](std::size_t i) { mesh.vertices[i] = how(mesh.vertices[i]); });
        }

        // A model's triangles, in its own coordinates: a closed surface.
        section::Mesh solidOf(const Item& item, const section::Monitor& monitor)
        {
            auto mesh = section::fromShape(item.form.shape, monitor);
            if (!section::repair(mesh, monitor))
                fail("tasks.error.edit_open", item.name);
            return mesh;
        }

        // Gives a model other triangles, in its own coordinates, in the colours it had there.
        void reshape(Item& item, const section::Mesh& mesh, const section::Monitor& monitor)
        {
            if (mesh.triangles.empty())
                fail("tasks.error.edit_nothing_left", item.name);
            item.form.paint = nullptr;
            if (!item.paint.isBlank())
            {
                item.paint.prepare(monitor.parallelFor);
                item.form.paint = item.paint.onto(
                    mesh.triangles.size(),
                    [&](std::size_t i) {
                        const auto [a, b, c] = mesh.corners(mesh.triangles[i]);
                        return geometry::paint::Spot{item.placement((a + b + c) * (1.0 / 3.0)), item.placement.rotation * cross(b - a, c - a)};
                    },
                    monitor.parallelFor);
            }
            item.form.shape = section::toShape(mesh, item.form.shape.precision().value_or(MeshPrecision::Single), monitor);
        }

        // A mesh as a model of its own: it turns around its middle.
        Added modelOf(section::Mesh mesh, std::string name, const section::Placement& where, MeshPrecision precision, const section::Monitor& monitor)
        {
            const Vec3 middle = section::bounds(mesh, monitor).center();
            move(mesh, {{}, -middle}, monitor);
            return {std::move(name), section::toShape(mesh, precision, monitor), section::toTransform(where.after({{}, middle}))};
        }

        SurfacePoint placed(const SurfacePoint& point, const section::Placement& where)
        {
            return {where(point.at), where.rotation * point.normal};
        }

        // A point of a model, in the model's own coordinates: it goes where the model goes.
        SurfacePoint onModel(const service::SceneService& scene, ModelId id, const SurfacePoint& where)
        {
            const auto* model = scene.find(id);
            return model == nullptr ? where : placed(where, inverse(service::placementOf(model->transform)));
        }

        Problem takeSnapshots(const service::SceneService& scene, const std::vector<ModelId>& ids, Edit& edit)
        {
            edit = {};
            for (const auto id : ids)
            {
                const auto* model = scene.find(id);
                if (model == nullptr)
                    return edit.problem = tr("tasks.error.model_gone", {{"name", nameOf(scene, id)}});
                Item item{id, model->name, {model->shape, model->transform, model->stretch, model->paint}, service::placementOf(model->transform), {}}; // handles: cheap
                item.paint.add(*model);
                edit.items.push_back(std::move(item));
            }
            return std::nullopt;
        }

        void run(const Work& work, Edit& edit, TaskContext& context)
        {
            try
            {
                platform::threading::LoopTeam::run(platform::threading::Dispatcher::getInstance(),
                                                   [&](platform::threading::LoopTeam& team) { work(edit, monitorOf(context, team)); });
            }
            catch (const section::SectionError& error)
            {
                platform::logger::clog("[edit] ", error.what());
                edit.problem = tr("tasks.error.edit_mesh");
                throw std::runtime_error(edit.problem);
            }
            catch (const std::runtime_error& error)
            {
                edit.problem = error.what();
                throw;
            }
        }

        EditReport commit(service::SceneService& scene, SceneEditor& editor, Edit& edit)
        {
            EditReport report;
            for (const auto id : edit.removed)
                editor.removeModel(id);
            for (Item& item : edit.items)
                if (std::ranges::find(edit.removed, item.id) == edit.removed.end())
                {
                    editor.setForm(item.id, std::move(item.form));
                    report.models.push_back(item.id);
                }
            for (Added& added : edit.added)
            {
                const auto id = scene.reserveId();
                editor.addModel(id, added.name, std::move(added.shape), {});
                editor.setTransform(id, added.transform);
                report.models.push_back(id);
            }
            return report;
        }

        // A task that edits these models: work() is given them in that order.
        Task editTask(service::SceneService& scene, SceneEditor& editor, std::string name, const std::vector<ModelId>& ids, Work work, Edited done)
        {
            const auto triangles = std::transform_reduce(ids.begin(), ids.end(), std::size_t{0}, std::plus{}, [&scene](ModelId id) {
                const auto* model = scene.find(id);
                return model != nullptr ? static_cast<std::size_t>(model->shape.triangleCount()) : std::size_t{0};
            });
            const auto edit      = std::make_shared<Edit>();
            Task       task;
            task.name      = std::move(name);
            task.operation = triangles >= kLargeSectionTriangles ? kLargeEditOperation : kEditOperation;
            task.writes    = ids;
            task.prepare   = [&scene, ids = ids, edit] { return takeSnapshots(scene, ids, *edit); };
            task.work      = [edit, triangles, work = std::move(work)](TaskContext& context) {
                platform::telemetry::annotate("triangles", static_cast<double>(triangles));
                run(work, *edit, context);
            };
            task.apply = [&scene, &editor, edit, done = done] {
                const auto report = commit(scene, editor, *edit);
                if (done)
                    done(report);
            };
            task.discard = [edit, done = std::move(done)] {
                if (done)
                    done({{}, edit->problem});
            };
            return task;
        }

        // The flat side of a model around a point of it, where it is in the scene.
        section::FlatFace sideOf(const Item& item, const SurfacePoint& where, section::Extent extent, const section::Monitor& monitor)
        {
            return section::moved(section::flatFaceAt(section::fromShape(item.form.shape, monitor), where.at, where.normal, extent, monitor), item.placement);
        }

        // How a model goes against another: exactly where it was cut from if both have all the same sides there, or that one side.
        section::Placement fitOf(const Item& moving, const SurfacePoint& side, const Item& still, const SurfacePoint& against, const section::Monitor& monitor)
        {
            using section::Extent;
            if (const auto all = section::faceOver(sideOf(moving, side, Extent::Plane, monitor), sideOf(still, against, Extent::Plane, monitor)))
                return *all;
            const auto mine   = sideOf(moving, side, Extent::Connected, monitor);
            const auto theirs = sideOf(still, against, Extent::Connected, monitor);
            const auto over   = section::faceOver(mine, theirs);
            return over ? *over : section::faceAgainst(mine, theirs, still.placement(against.at));
        }

        const char* nameKey(service::SolidKind kind)
        {
            constexpr std::array kNames{"edit.solids.box", "edit.solids.cylinder", "edit.solids.cone", "edit.solids.sphere", "edit.solids.tube"};
            return kNames.at(static_cast<std::size_t>(kind));
        }
    } // namespace

    Task solidTask(service::SceneService& scene, SceneEditor& editor, const service::Solid& solid, const service::Vec3& at, Edited done)
    {
        const std::string name = tr(nameKey(solid.kind));
        return editTask(
            scene, editor, tr("tasks.name.solid", {{"name", name}}), {},
            [solid, at, name = name](Edit& edit, const section::Monitor& monitor) {
                if (!solid.isPossible())
                    fail("tasks.error.edit_solid");
                edit.added.push_back(modelOf(section::meshOf(solid), name, {{}, {at.x, at.y, 0.0}}, MeshPrecision::Double, monitor));
            },
            std::move(done));
    }

    Task combineTask(service::SceneService& scene, SceneEditor& editor, service::ModelId model, const WithOthers& with, Edited done)
    {
        std::vector<ModelId> ids{model};
        ids.insert(ids.end(), with.models.begin(), with.models.end());
        const bool takesOut = with.how == service::Combination::Without;
        return editTask(
            scene, editor, tr(takesOut ? "tasks.name.subtract" : "tasks.name.intersect", {{"name", nameOf(scene, model)}}), ids,
            [takesOut, how = with.how, keepsOthers = with.keeps](Edit& edit, const section::Monitor& monitor) {
                Item&        first  = edit.items.front();
                auto         mesh   = solidOf(first, monitor.part(0.0, 0.1));
                const double before = section::volumeOf(mesh, monitor);
                const auto   count  = static_cast<double>(edit.items.size() - 1);
                for (std::size_t i = 1; i < edit.items.size(); ++i)
                {
                    auto       other = solidOf(edit.items[i], monitor);
                    const auto place = inverse(first.placement).after(edit.items[i].placement);
                    move(other, place, monitor);
                    const auto from = static_cast<double>(i - 1);
                    mesh            = section::combine(std::move(mesh), std::move(other), how, monitor.part(0.1 + 0.8 * from / count, 0.1 + 0.8 * (from + 1.0) / count)).mesh;
                }
                constexpr double kSame = 1e-9;
                if (!takesOut && mesh.triangles.empty())
                    fail("tasks.error.edit_nothing_common");
                if (takesOut && std::abs(section::volumeOf(mesh, monitor) - before) <= kSame * before)
                    fail("tasks.error.edit_apart", first.name);
                reshape(first, mesh, monitor.part(0.9, 1.0));
                for (std::size_t i = 1; i < edit.items.size() && !keepsOthers; ++i)
                    edit.removed.push_back(edit.items[i].id);
            },
            std::move(done));
    }

    Task drillTask(service::SceneService& scene, SceneEditor& editor, service::ModelId model, const service::SurfacePoint& where, const service::Drill& drill, Edited done)
    {
        return editTask(
            scene, editor, tr("tasks.name.drill", {{"name", nameOf(scene, model)}}), {model},
            [point = onModel(scene, model, where), drill](Edit& edit, const section::Monitor& monitor) {
                Item&        item  = edit.items.front();
                auto         mesh  = solidOf(item, monitor.part(0.0, 0.2));
                const double depth = drill.depth > 0.0 ? drill.depth : 1.1 * length(section::bounds(mesh, monitor).size());
                auto         hole  = section::holeAt(point.at, point.normal, drill.diameter, depth);
                reshape(item, section::combine(std::move(mesh), std::move(hole), service::Combination::Without, monitor.part(0.2, 0.9)).mesh, monitor.part(0.9, 1.0));
            },
            std::move(done));
    }

    Task groundTask(service::SceneService& scene, SceneEditor& editor, service::ModelId model, const service::SurfacePoint& where, Edited done)
    {
        return editTask(
            scene, editor, tr("tasks.name.ground", {{"name", nameOf(scene, model)}}), {model},
            [point = onModel(scene, model, where)](Edit& edit, const section::Monitor& monitor) {
                Item&      item  = edit.items.front();
                const auto there = placed(point, item.placement);
                auto       how   = section::turnOnto(there.normal, {0.0, 0.0, -1.0});
                auto       place = section::Placement{how, there.at - how * there.at}.after(item.placement);
                place.move.z -= service::boxAround(item.form.shape, place, monitor.parallelFor).min.z;
                item.form.transform = section::toTransform(place);
            },
            std::move(done));
    }

    Task turnTask(service::SceneService& scene, SceneEditor& editor, service::ModelId model, const service::SurfacePoint& around, double degrees, Edited done)
    {
        return editTask(
            scene, editor, tr("tasks.name.turn", {{"name", nameOf(scene, model)}}), {model},
            [around, degrees](Edit& edit, const section::Monitor& /*monitor*/) {
                Item& item          = edit.items.front();
                item.form.transform = section::toTransform(section::turnAround(around.at, around.normal, degrees * std::numbers::pi / 180.0).after(item.placement));
            },
            std::move(done));
    }

    Task fitTask(service::SceneService& scene, SceneEditor& editor, const OnModel& moving, const OnModel& still, Edited done)
    {
        return editTask(
            scene, editor, tr("tasks.name.fit", {{"name", nameOf(scene, moving.model)}, {"other", nameOf(scene, still.model)}}), {moving.model, still.model},
            [side = onModel(scene, moving.model, moving.where), against = onModel(scene, still.model, still.where)](Edit& edit, const section::Monitor& monitor) {
                Item&      item  = edit.items.front();
                const Item other = std::move(edit.items.back());
                edit.items.pop_back(); // it stays as it is
                item.form.transform = section::toTransform(fitOf(item, side, other, against, monitor).after(item.placement));
            },
            std::move(done));
    }

    Task jointTask(service::SceneService& scene, SceneEditor& editor, const OnModel& first, service::ModelId second, const service::HandJoint& joint, Edited done)
    {
        return editTask(
            scene, editor, tr("tasks.name.hand_joint", {{"name", nameOf(scene, first.model)}, {"other", nameOf(scene, second)}}), {first.model, second},
            [point = onModel(scene, first.model, first.where), joint](Edit& edit, const section::Monitor& monitor) {
                Item&      one   = edit.items.front();
                Item&      two   = edit.items.back();
                const auto place = inverse(one.placement).after(two.placement);
                const auto mine  = solidOf(one, monitor.part(0.0, 0.1));
                auto       other = solidOf(two, monitor.part(0.1, 0.2));
                move(other, place, monitor);
                auto made = section::joinByHand(mine, other, joint, point.at, point.normal, monitor.part(0.2, 0.9));
                if (!made)
                    fail("tasks.error.edit_no_room");
                move(made->second, inverse(place), monitor);
                reshape(one, made->first, monitor.part(0.9, 0.95));
                reshape(two, made->second, monitor.part(0.95, 1.0));
                if (made->dowel)
                    edit.added.push_back(modelOf(std::move(*made->dowel), tr("edit.dowel_name", {{"name", stemOf(one.name)}}), one.placement, MeshPrecision::Double, monitor));
            },
            std::move(done));
    }
} // namespace application::tasks
