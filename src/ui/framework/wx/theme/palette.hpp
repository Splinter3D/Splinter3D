#pragma once

#include <cstdint>
#include <wx/colour.h>

namespace ui::framework::wx::theme
{
    /** @brief Which of the two looks the app has, as the website's. */
    enum class Mode : std::uint8_t
    {
        Dark,
        Light,
    };

    /**
     * @brief The colours of a look: those of splinter3d.com (its palette.css
     * and styles.css), so the app and the website are told apart by nothing.
     */
    struct Palette
    {
        wxColour window;     ///< behind everything (--bg-main)
        wxColour bar;        ///< the bar at the top, the title bar (--bg-navbar)
        wxColour card;       ///< a box that groups things (--bg-card)
        wxColour field;      ///< where one types or picks
        wxColour raised;     ///< a button at rest
        wxColour hovered;    ///< a button the mouse is on
        wxColour border;     ///< around cards, fields and buttons (--surface-border)
        wxColour text;       ///< --text
        wxColour muted;      ///< hints, units (--muted)
        wxColour accent;     ///< the brand's orange (--orange)
        wxColour accentText; ///< orange that can be read on window and card (--orange-text)
        wxColour accentSoft; ///< behind what is picked or pressed in (--accent-soft)
        wxColour onAccent;   ///< text on accent (--cta-primary-text)
        wxColour error;      ///< text about what is wrong: the one colour the website has no need for
        wxColour skyTop;     ///< the 3D view's background, from there...
        wxColour skyBottom;  ///< ...to there
    };

    [[nodiscard]] const Palette& paletteOf(Mode mode);

    /** @brief The colour a share of the way (0 to 1) from one to another. */
    [[nodiscard]] wxColour blend(const wxColour& from, const wxColour& to, double share);
} // namespace ui::framework::wx::theme
