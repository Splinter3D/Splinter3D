#pragma once

#include "application/service/paint.hpp"

#include <Quantity_Color.hxx>
#include <wx/colour.h>

namespace ui::framework::occt
{
    /** @brief A colour as the renderer takes it: linear. */
    [[nodiscard]] inline Quantity_Color toQuantity(const application::service::Rgb& colour)
    {
        return {colour.red / 255.0, colour.green / 255.0, colour.blue / 255.0, Quantity_TOC_sRGB};
    }

    [[nodiscard]] inline Quantity_Color toQuantity(const wxColour& colour)
    {
        return toQuantity(application::service::Rgb{colour.Red(), colour.Green(), colour.Blue()});
    }
} // namespace ui::framework::occt
