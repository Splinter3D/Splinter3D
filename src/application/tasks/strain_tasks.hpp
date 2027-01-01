#pragma once

#include "application/service/model_loads.hpp"
#include "application/service/scene_service.hpp"
#include "section_tasks.hpp"
#include "task.hpp"

#include <functional>
#include <string>

namespace application::tasks
{
    /** @brief How strained a model is by its loads, in one piece. */
    struct StrainReport
    {
        service::ModelId model = 0;
        std::string      name;
        double           worst = 0.0;     // 1: all that is safe (see geometry::section::Strain)
        service::Vec3    worstAt{};       // in the scene, as the model was when that was worked out
        bool             isLoose = false; // some of the model is not connected to what holds it, and was left out
        bool             isSure  = true;  // whether it can be relied on (see geometry::section::StressField::isSure())
        double           scale   = 1.0;   // the strain drawn as 1 in shades
        StrainShades     shades  = nullptr;
    };

    /**
     * @brief "Strain in <model>": works out how strained a model is by loads
     * (see docs/SECTIONING.md). Changes nothing in the scene.
     *
     * @param loads In the model's own coordinates; `down` is the scene's,
     * whatever it says.
     * @param core What is inside of it once printed (see service::coreOf()).
     * @param done Told the result, on the UI thread.
     */
    [[nodiscard]] Task strainTask(const service::SceneService&             scene,
                                  service::ModelId                         id,
                                  const service::Loads&                    loads,
                                  const geometry::section::Core&           core,
                                  std::function<void(const StrainReport&)> done);
} // namespace application::tasks
