#pragma once

#include "application/service/workshop.hpp"

#include <Graphic3d_ShaderProgram.hxx>

/**
 * @file workshop_shader.hpp
 * @brief How the workshop is drawn: one program for all of it. The light is
 * in its corners already, so what is left is what surfaces look like close up
 * (wood, concrete...), what shines in them, and the sun through the windows.
 */

namespace ui::framework::occt
{
    /** @brief For the room itself. */
    [[nodiscard]] occ::handle<Graphic3d_ShaderProgram> makeWorkshopProgram(const application::service::Workshop& workshop);

    /** @brief For the shadow under the models: black, as dense as its corners say. */
    [[nodiscard]] occ::handle<Graphic3d_ShaderProgram> makeShadowProgram();
} // namespace ui::framework::occt
