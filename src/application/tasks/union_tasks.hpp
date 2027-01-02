#pragma once

#include "application/service/scene_service.hpp"
#include "scene_editor.hpp"
#include "task.hpp"
#include "task_manager.hpp"

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace application::tasks
{
    /** @brief What uniting models gave. */
    struct UnionReport
    {
        std::string                   name;       // of the new model
        service::ModelId              model = 0;  // the new one
        std::vector<service::ModelId> sources;    // those it replaces
        std::size_t                   solids = 0; // more than 1 if some of it touches nothing else
    };

    /**
     * @brief Whether a task is queued or running that other models will take
     * the place of this one in: its parts (see sectionTask()), or a union. One
     * more would find it gone.
     */
    [[nodiscard]] bool isBeingReplaced(const TaskManager& tasks, service::ModelId id);

    /**
     * @brief "Unite N models": replaces models with one that holds all that is
     * inside any of them, where they are in the scene (see
     * geometry/section/unite.hpp). What is inside another disappears, and so
     * do the faces where two touch.
     *
     * It takes at least two models, whose surfaces are closed but for holes
     * too small to matter: the task fails, and says which model is at fault.
     *
     * @param done Told the result, on the UI thread, once the scene has changed.
     */
    [[nodiscard]] Task unionTask(service::SceneService&                  scene,
                                 SceneEditor&                            editor,
                                 const std::vector<service::ModelId>&    ids,
                                 std::function<void(const UnionReport&)> done = {});
} // namespace application::tasks
