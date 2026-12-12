#include "theme_manager.hpp"

#include <algorithm>
#include <iterator>
#include <ranges>
#include <vector>

namespace ui::framework::wx::theme
{
    namespace
    {
        // root and every window under it, parents before their children.
        std::vector<wxWindow*> windowTree(wxWindow* root)
        {
            std::vector<wxWindow*> windows{root};
            for (std::size_t i = 0; i < windows.size(); ++i)
            {
                const wxWindowList& children = windows[i]->GetChildren(); // the window's: stays valid as windows grows
                std::ranges::copy(children, std::back_inserter(windows));
            }
            return windows;
        }
    } // namespace

    ThemeManager& ThemeManager::get()
    {
        static ThemeManager instance;
        return instance;
    }

    void ThemeManager::setDark(bool enabled)
    {
        dark_ = enabled;
    }

    bool ThemeManager::isDark() const
    {
        return dark_;
    }

    void ThemeManager::setFontSize(int points)
    {
        font_size_ = points;
    }

    int ThemeManager::getFontSize() const
    {
        return font_size_;
    }

    void ThemeManager::apply(wxWindow* window) const
    {
        if (window == nullptr)
            return;

        const wxColour background =
            dark_
                ? wxColour(30, 30, 30)
                : wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW);

        const wxColour foreground =
            dark_
                ? wxColour(220, 220, 220)
                : wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);

        for (auto* each : windowTree(window))
        {
            each->SetBackgroundColour(background);
            each->SetForegroundColour(foreground);
            each->Refresh();
        }
    }

    void ThemeManager::applyFontSize(wxWindow* window, int points)
    {
        if (window == nullptr)
            return;

        const std::vector<wxWindow*> windows = windowTree(window);
        for (auto* each : windows)
        {
            wxFont font = each->GetFont();
            font.SetPointSize(points);
            each->SetFont(font);
        }
        // Children before their parents, whose layout depends on their sizes.
        for (auto* each : std::views::reverse(windows))
        {
            each->Refresh();
            each->Layout();
        }
    }

} // namespace ui::framework::wx::theme
