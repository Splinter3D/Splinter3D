#pragma once

#include "application/service/scene_geometry.hpp"
#include "application/service/scene_service.hpp"
#include "scene_editor.hpp"
#include "task.hpp"

#include <functional>
#include <optional>
#include <vector>

namespace application::tasks
{
    /// The Dispatcher operation models are scaled under.
    inline constexpr const char* kScaleOperation = "model.scale";

    /** @brief The box around these models as they are placed, touching them; nothing if there is none of them. */
    [[nodiscard]] std::optional<service::Box3> boxAround(const service::SceneService& scene, const std::vector<service::ModelId>& models);

    /**
     * @brief How many times as large as it came in a model is, whatever the
     * direction: for one stretched, what gives it the volume it has.
     */
    [[nodiscard]] double scaleOf(const service::SceneService::Model& model);

    /** @brief Told that a model was scaled, and how, for what goes with it. */
    using Scaled = std::function<void(service::ModelId model, const service::Linear& how)>;

    /**
     * @brief "Scale <model>": makes models `factors` times as large along the
     * axes of the scene, all together: they keep their places among one
     * another, and what they stand on. Their meshes are changed, so all that
     * is done with them next (splitting, exporting) is at that size; their
     * B-Reps are forgotten.
     *
     * @param done Told of each, once it is scaled.
     */
    [[nodiscard]] Task scaleTask(const service::SceneService&         scene,
                                 SceneEditor&                         editor,
                                 const std::vector<service::ModelId>& models,
                                 const service::Vec3&                 factors,
                                 Scaled                               done = {});

    /** @brief "Mirror <model>": turns models into what a mirror across an axis (0: X, 1: Y, 2: Z) would show, all together, around their middle. */
    [[nodiscard]] Task mirrorTask(const service::SceneService&         scene,
                                  SceneEditor&                         editor,
                                  const std::vector<service::ModelId>& models,
                                  std::size_t                          axis,
                                  Scaled                               done = {});
} // namespace application::tasks
