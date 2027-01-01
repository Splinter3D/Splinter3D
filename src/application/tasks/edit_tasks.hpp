#pragma once

#include "application/service/scene_service.hpp"
#include "application/service/shaping.hpp"
#include "scene_editor.hpp"
#include "task.hpp"

#include <functional>
#include <string>
#include <vector>

/**
 * @file edit_tasks.hpp
 * @brief Shaping models, and putting them together by hand (see docs/EDITING.md).
 *
 * Points and directions are those of the scene when the task is made; the task
 * keeps them on the model they are on, should it move meanwhile. A model stays
 * the same one, with its name, its place and its colours.
 */

namespace application::tasks
{
    /** @brief How an edit ended. */
    struct EditReport
    {
        std::vector<service::ModelId> models;  // those changed, then those added; none if it did not work
        std::string                   problem; // why it did not; empty if it was cancelled
    };

    /** @brief Told on the UI thread, once the scene has changed or won't. */
    using Edited = std::function<void(const EditReport&)>;

    /** @brief Adds a solid to the scene, standing on the ground around a point of it. */
    [[nodiscard]] Task solidTask(service::SceneService& scene, SceneEditor& editor, const service::Solid& solid, const service::Vec3& at, Edited done = {});

    /** @brief What to do to a model with others. */
    struct WithOthers
    {
        std::vector<service::ModelId> models;
        service::Combination          how   = service::Combination::Without;
        bool                          keeps = false; ///< Whether the others stay in the scene.
    };

    /**
     * @brief Takes other models out of one, or leaves of it only what is in
     * each of them as well. The others go, unless they are to be kept.
     */
    [[nodiscard]] Task combineTask(service::SceneService& scene, SceneEditor& editor, service::ModelId model, const WithOthers& with, Edited done = {});

    /** @brief Drills a hole into a model, straight into its surface at a point. */
    [[nodiscard]] Task drillTask(service::SceneService& scene, SceneEditor& editor, service::ModelId model, const service::SurfacePoint& where, const service::Drill& drill, Edited done = {});

    /** @brief Turns a model for the side a point is on to lie on the ground. */
    [[nodiscard]] Task groundTask(service::SceneService& scene, SceneEditor& editor, service::ModelId model, const service::SurfacePoint& where, Edited done = {});

    /** @brief Turns a model around an axis through a point, by degrees. */
    [[nodiscard]] Task turnTask(service::SceneService& scene, SceneEditor& editor, service::ModelId model, const service::SurfacePoint& around, double degrees, Edited done = {});

    /** @brief A point of a model. */
    struct OnModel
    {
        service::ModelId      model = 0;
        service::SurfacePoint where;
    };

    /** @brief Moves a model for a flat side of it to lie against one of another (see geometry/section/face_fit.hpp). */
    [[nodiscard]] Task fitTask(service::SceneService& scene, SceneEditor& editor, const OnModel& moving, const OnModel& still, Edited done = {});

    /**
     * @brief Makes a joint in both of two parts that touch, at a point of the
     * first's surface (see geometry::section::joinByHand()). It fails if there
     * is no room for it. A dowel is added as a model, where it goes.
     */
    [[nodiscard]] Task jointTask(service::SceneService& scene, SceneEditor& editor, const OnModel& first, service::ModelId second, const service::HandJoint& joint, Edited done = {});
} // namespace application::tasks
