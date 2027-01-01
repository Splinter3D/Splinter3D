#pragma once

#include "application/service/scene_service.hpp"

#include <string>

/**
 * @file model_names.hpp
 * @brief What tasks call the models they work on, and those they make of them.
 */

namespace application::tasks
{
    /** @brief A to Z in lower case; the rest as it is. */
    [[nodiscard]] std::string lowercase(std::string text);

    /** @brief A model's name without the extension of the file it comes from, nor the number that tells it from others. */
    [[nodiscard]] std::string stemOf(const std::string& name);

    /** @brief The name of a model, or "model" if it is gone. */
    [[nodiscard]] std::string nameOf(const service::SceneService& scene, service::ModelId id);
} // namespace application::tasks
