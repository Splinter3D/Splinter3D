#pragma once

#include "palette.hpp"

#include <cstdint>
#include <wx/wx.h>

namespace ui::framework::wx::theme
{
    /// The look: "dark", "light" or "system" (a Choice setting).
    inline constexpr const char* kThemeSetting = "appearance.theme";

    /** @brief What a window is, when its class does not tell how it should look. */
    enum class Role : std::uint8_t
    {
        Plain,
        Bar,     ///< the bar at the top: darker, and so is what it holds
        Card,    ///< a panel drawn as a box with round corners
        Primary, ///< the button of what one came to do: orange
        Muted,   ///< a hint
        Heading, ///< the title of a page or of a group
    };

    /**
     * @brief Gives the app the look of splinter3d.com: its colours, dark or
     * light, its round corners and its orange buttons.
     *
     * start() is called once, before the first window: it has the system draw
     * what is its own (menus, scroll bars, title bars) dark or light. Then
     * apply() colours a window and all it holds: each window after it was
     * built, and what is added to it later. On Windows, buttons, check boxes
     * and drop-down lists are drawn by the app (see control_painter.hpp);
     * elsewhere they are the system's, in these colours.
     */
    class ThemeManager
    {
      public:
        static ThemeManager& get();

        /** @brief Declares kThemeSetting and takes the look it says. Before any window is created. */
        void start();

        /**
         * @brief Takes the look kThemeSetting says now, for the windows created
         * from now on. False if it can only be at the next start: on Windows,
         * once dark, the system's own parts stay so.
         */
        bool restart();

        /** @brief Whether the look is the one kThemeSetting says. */
        [[nodiscard]] bool isAsSet() const;

        /**
         * @brief Changes current theme mode.
         */
        void setDark(bool enabled);
        /**
         * @brief Returns current theme mode.
         */
        bool isDark() const;

        /** @brief The colours of the current look. */
        [[nodiscard]] const Palette& palette() const;

        /**
         * @brief Changes current theme font.
         */
        void setFontSize(int points);
        /**
         * @brief Returns current theme font.
         */
        int getFontSize() const;

        /**
         * @brief Applies theme recursively to a window tree.
         */
        void apply(wxWindow* window) const;
        /**
         * @brief Changes font size recursively.
         */
        static void applyFontSize(wxWindow* window, int points);

        /** @brief Says what a window is; apply() then draws it so. */
        static void               setRole(wxWindow* window, Role role);
        [[nodiscard]] static Role roleOf(const wxWindow* window);

      private:
        ThemeManager()  = default;
        bool dark_      = false;
        int  font_size_ = 11;
    };

} // namespace ui::framework::wx::theme
