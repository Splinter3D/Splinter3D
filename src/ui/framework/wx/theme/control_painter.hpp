#pragma once

#include "theme_manager.hpp"

#include <wx/clntdata.h>

class wxWindow;

namespace ui::framework::wx::theme
{
    /** @brief What the theme knows of a window: kept by it, as its client object. */
    struct WindowStyle final : public wxClientData
    {
        Role role      = Role::Plain;
        bool isPainted = false; ///< the app draws it (see paintOver())
        bool isHot     = false; ///< the mouse is on it
        bool isDown    = false; ///< a button held down on it
    };

    /** @brief The style of a window, made if it has none. */
    WindowStyle& styleOf(wxWindow& window);

    /**
     * @brief Has a button, a check box, a drop-down list, a card or the frame
     * of a field drawn by the app in the theme's look, over what the system
     * would draw. What it does stays the system's: keys, clicks, screen
     * readers.
     *
     * Does nothing twice, nor for other windows, nor where the system does not
     * let an app draw its controls (all but cards, anywhere but on Windows).
     */
    void paintOver(wxWindow& window);
} // namespace ui::framework::wx::theme
