#pragma once

#include "application/service/assembly_motion.hpp"
#include "application/service/model_loads.hpp"
#include "application/service/scene_service.hpp"
#include "section_tasks.hpp"
#include "task.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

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
        // Of a split model, assembled (see assemblyStrainTask()); `model` is then its first part:
        std::vector<StrainShades>  parts{};          // NOLINT(readability-redundant-member-init): designated initializers may leave it out. The shades of each
        std::vector<StrainedJoint> joints{};         // NOLINT(readability-redundant-member-init): the same. On the same scale as `worst`
        bool                       isBare = false;   // some parts bear something with no joint between them: only glue holds them
        StrainShades               balls  = nullptr; // one for each joint, in its colour, to draw over the parts; null without joints

        /** @brief The most strained joint; null if none bears anything. */
        [[nodiscard]] const StrainedJoint* worstJoint() const;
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

    /** @brief What the loads of its parts are to an assembly, in its axes. Down is the scene's as the model was split. */
    [[nodiscard]] service::Loads loadsOn(const service::Assembly& assembly, const service::ModelLoads& loads, bool weight);

    /**
     * @brief "Strain in <model>", for a split one once it is assembled: in
     * the plastic of every part, and in every joint.
     *
     * The parts are taken to be held as firmly as if they were one piece. What
     * goes from each to the next then tells what the joints between them bear.
     *
     * @param assembly Whole: none of its parts is missing.
     * @param loads In the assembly's axes (see loadsOn()).
     */
    [[nodiscard]] Task assemblyStrainTask(const service::SceneService&             scene,
                                          const service::Assembly&                 assembly,
                                          const service::Loads&                    loads,
                                          const geometry::section::Core&           core,
                                          std::function<void(const StrainReport&)> done);

    /** @brief What a split already told of its model assembled; nothing if it had no loads, or cut nothing. */
    [[nodiscard]] std::optional<StrainReport> strainOfSplit(const SectionReport& split, const service::Assembly& assembly, const geometry::section::Core& core);
} // namespace application::tasks
