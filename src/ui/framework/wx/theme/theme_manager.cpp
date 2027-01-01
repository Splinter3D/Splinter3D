#include "theme_manager.hpp"

#include "control_painter.hpp"
#include "platform/settings/settings_registry.hpp"

#include <algorithm>
#include <iterator>
#include <ranges>
#include <string>
#include <vector>
#include <wx/anybutton.h>
#include <wx/app.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/combobox.h>
#include <wx/glcanvas.h>
#include <wx/hyperlink.h>
#include <wx/listbox.h>
#include <wx/listctrl.h>
#include <wx/settings.h>
#include <wx/spinctrl.h>
#include <wx/statusbr.h>
#include <wx/textctrl.h>
#include <wx/toplevel.h>
#if defined(__WXMSW__)
#include <wx/dynlib.h>
#include <wx/msw/darkmode.h>
#include <wx/msw/wrapwin.h>
#endif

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

        template <typename... Kinds>
        bool isAnyOf(const wxWindow* window)
        {
            return ((dynamic_cast<const Kinds*>(window) != nullptr) || ...);
        }

        wxColour backgroundOf(const wxWindow& window, Role role, const Palette& palette)
        {
            if (role == Role::Bar || isAnyOf<wxStatusBar>(&window))
                return palette.bar;
            if (role == Role::Card)
                return palette.card;
            if (isAnyOf<wxTextCtrl, wxListBox, wxListCtrl, wxChoice, wxComboBox, wxSpinCtrlDouble, wxSpinCtrl>(&window))
                return palette.field;
            const wxWindow* const parent = window.IsTopLevel() ? nullptr : window.GetParent();
            return parent != nullptr ? parent->GetBackgroundColour() : palette.window;
        }

        void colourButton(wxWindow& button, [[maybe_unused]] Role role, [[maybe_unused]] const Palette& palette)
        {
#if !defined(__WXMSW__) // there, paintOver() draws it: with colours of its own, the system would draw it too
            button.SetBackgroundColour(role == Role::Primary ? palette.accent : palette.raised);
            button.SetForegroundColour(role == Role::Primary ? palette.onAccent : palette.text);
#endif
            paintOver(button);
        }

        void colour(wxWindow& window, const Palette& palette)
        {
            const Role role = ThemeManager::roleOf(&window);
            if (isAnyOf<wxGLCanvas>(&window))
                return; // it draws all of itself
            if (isAnyOf<wxAnyButton, wxCheckBox>(&window))
            {
                colourButton(window, role, palette);
                return;
            }
            window.SetBackgroundColour(backgroundOf(window, role, palette));
            window.SetForegroundColour(role == Role::Muted ? palette.muted : palette.text);
            if (auto* link = dynamic_cast<wxHyperlinkCtrl*>(&window); link != nullptr)
            {
                link->SetNormalColour(palette.accentText);
                link->SetHoverColour(palette.accent);
                link->SetVisitedColour(palette.accentText);
            }
            paintOver(window);
        }

        bool isSystemDark()
        {
            return wxSystemSettings::GetAppearance().AreAppsDark();
        }

        bool wantsDark()
        {
            const std::string wanted = platform::settings::SettingsRegistry::getInstance().get(kThemeSetting);
            return wanted == "system" ? isSystemDark() : wanted != "light";
        }

#if defined(__WXMSW__)
        // The website's dark colours for what Windows, or wxWidgets, draws.
        class SiteColours final : public wxDarkModeSettings
        {
          public:
            SiteColours() = default;

            wxColour GetColour(wxSystemColour index) override
            {
                const Palette& palette = paletteOf(Mode::Dark);
                switch (index)
                {
                    case wxSYS_COLOUR_WINDOW:
                    case wxSYS_COLOUR_LISTBOX:
                        return palette.field;
                    case wxSYS_COLOUR_BTNFACE:
                    case wxSYS_COLOUR_APPWORKSPACE:
                        return palette.window;
                    case wxSYS_COLOUR_MENU:
                    case wxSYS_COLOUR_INFOBK:
                    case wxSYS_COLOUR_ACTIVECAPTION:
                    case wxSYS_COLOUR_INACTIVECAPTION:
                        return palette.bar;
                    case wxSYS_COLOUR_WINDOWTEXT:
                    case wxSYS_COLOUR_BTNTEXT:
                    case wxSYS_COLOUR_CAPTIONTEXT:
                    case wxSYS_COLOUR_HIGHLIGHTTEXT:
                    case wxSYS_COLOUR_INFOTEXT:
                    case wxSYS_COLOUR_LISTBOXHIGHLIGHTTEXT:
                    case wxSYS_COLOUR_LISTBOXTEXT:
                    case wxSYS_COLOUR_MENUTEXT:
                        return palette.text;
                    case wxSYS_COLOUR_GRAYTEXT:
                    case wxSYS_COLOUR_INACTIVECAPTIONTEXT:
                        return palette.muted;
                    case wxSYS_COLOUR_HIGHLIGHT:
                    case wxSYS_COLOUR_MENUHILIGHT:
                        return blend(palette.window, palette.accent, 0.35);
                    case wxSYS_COLOUR_HOTLIGHT:
                        return palette.accentText;
                    case wxSYS_COLOUR_BTNSHADOW:
                    case wxSYS_COLOUR_BTNHIGHLIGHT:
                    case wxSYS_COLOUR_MENUBAR:
                        return palette.border;
                    default:
                        return wxDarkModeSettings::GetColour(index);
                }
            }

            wxColour GetMenuColour(wxMenuColour which) override
            {
                const Palette& palette = paletteOf(Mode::Dark);
                switch (which)
                {
                    case wxMenuColour::StandardFg:
                        return palette.text;
                    case wxMenuColour::StandardBg:
                        return palette.bar;
                    case wxMenuColour::DisabledFg:
                        return blend(palette.bar, palette.muted, 0.5);
                    case wxMenuColour::HotBg:
                        return palette.hovered;
                    default:
                        return wxDarkModeSettings::GetMenuColour(which);
                }
            }

            wxPen GetBorderPen() override
            {
                return {paletteOf(Mode::Dark).border};
            }
        };

        // The title bar in the colour of the bar under it (Windows 11; others keep theirs).
        void colourTitleBar(const wxWindow& window, const Palette& palette)
        {
            using SetAttribute                     = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
            constexpr DWORD               kCaption = 35; // DWMWA_CAPTION_COLOR, and the text's: not in every SDK
            constexpr DWORD               kText    = 36;
            static const wxDynamicLibrary library("dwmapi.dll", wxDL_VERBATIM | wxDL_QUIET);
            if (!library.IsLoaded())
                return;
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): how a library hands over its functions
            const auto set = reinterpret_cast<SetAttribute>(library.RawGetSymbol("DwmSetWindowAttribute"));
            if (set == nullptr)
                return;
            const COLORREF caption = palette.bar.GetPixel();
            const COLORREF text    = palette.text.GetPixel();
            set(window.GetHandle(), kCaption, &caption, sizeof caption);
            set(window.GetHandle(), kText, &text, sizeof text);
        }
#endif
    } // namespace

    ThemeManager& ThemeManager::get()
    {
        static ThemeManager instance;
        return instance;
    }

    void ThemeManager::start()
    {
        using platform::settings::Kind;
        platform::settings::SettingsRegistry::getInstance().add(
            {kThemeSetting, "settings.section.general", "settings.appearance.theme", "", Kind::Choice, "dark", {{"dark", "settings.appearance.dark"}, {"light", "settings.appearance.light"}, {"system", "settings.appearance.system"}}});
        restart();
    }

    bool ThemeManager::restart()
    {
        const bool dark = wantsDark();
#if defined(__WXMSW__)
        static bool isSystemSet = false; // what Windows draws was made dark
        if (dark)
        {
            // wxWidgets owns the colours.
            if (!isSystemSet && !wxTheApp->MSWEnableDarkMode(wxApp::DarkMode_Always, new SiteColours()))
                wxLogDebug("This Windows has no dark mode: its menus and scroll bars stay light.");
            isSystemSet = true;
        }
        else if (isSystemSet)
            return !dark_; // no way back
#else
        if (wxTheApp != nullptr)
            wxTheApp->SetAppearance(dark ? wxApp::Appearance::Dark : wxApp::Appearance::Light);
#endif
        dark_ = dark;
        return true;
    }

    bool ThemeManager::isAsSet() const
    {
        return wantsDark() == dark_;
    }

    void ThemeManager::setDark(bool enabled)
    {
        dark_ = enabled;
    }

    bool ThemeManager::isDark() const
    {
        return dark_;
    }

    const Palette& ThemeManager::palette() const
    {
        return paletteOf(dark_ ? Mode::Dark : Mode::Light);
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
        for (auto* each : windowTree(window))
        {
#if defined(__WXMSW__)
            if (each->IsTopLevel())
                colourTitleBar(*each, palette());
#endif
            colour(*each, palette());
            each->Refresh();
        }
    }

    void ThemeManager::setRole(wxWindow* window, Role role)
    {
        if (window == nullptr)
            return;
        styleOf(*window).role = role;
        if (role == Role::Heading)
        {
            constexpr float kLarger = 1.15F;
            window->SetFont(window->GetFont().Bold().Scaled(kLarger));
        }
    }

    Role ThemeManager::roleOf(const wxWindow* window)
    {
        const auto* const style = window != nullptr ? dynamic_cast<const WindowStyle*>(window->GetClientObject()) : nullptr;
        return style != nullptr ? style->role : Role::Plain;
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
