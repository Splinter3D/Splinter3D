#include "ui/icons/Icons.hpp"

#include "ui/framework/wx/theme/theme_manager.hpp"

#include <algorithm>
#include <array>
#include <string>

namespace ui::icons
{
    namespace
    {
        constexpr const char* eyeSvg =
            "<path d='M1 12s4-8 11-8 11 8 11 8-4 8-11 8-11-8-11-8z'/>"
            "<circle cx='12' cy='12' r='3'/>";

        constexpr const char* eyeOffSvg =
            "<path d='M1 12s4-8 11-8 11 8 11 8-4 8-11 8-11-8-11-8z'/>"
            "<circle cx='12' cy='12' r='3'/>"
            "<line x1='3' y1='3' x2='21' y2='21'/>";

        constexpr const char* trashSvg =
            "<polyline points='3 6 5 6 21 6'/>"
            "<path d='M19 6l-1 14a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2L5 6'/>"
            "<path d='M10 11v6M14 11v6'/>"
            "<path d='M9 6V4a1 1 0 0 1 1-1h4a1 1 0 0 1 1 1v2'/>";

        // this ensure that the icons are connected to the enum name
        constexpr std::array<const char*, IconCount> svgs = [] {
            std::array<const char*, IconCount> a{};
            a[IconEye]    = eyeSvg;
            a[IconEyeOff] = eyeOffSvg;
            a[IconTrash]  = trashSvg;
            return a;
        }();
    } // namespace

    wxBitmapBundle MakeIcon(const char* pathsSvg, int size)
    {
        const wxColour&   c = ui::framework::wx::theme::ThemeManager::get().palette().text;
        const std::string svg =
            std::string("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' "
                        "fill='none' stroke='") +
            c.GetAsString(wxC2S_HTML_SYNTAX).ToStdString() +
            "' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>" +
            pathsSvg + "</svg>";

        // A bundle, not a bitmap: rendered at the display's scale (a 1x
        // bitmap is blurred on Retina, and misplaced in list rows).
        return wxBitmapBundle::FromSVG(svg.c_str(), wxSize(size, size));
    }

    std::vector<wxBitmapBundle> ListIcons()
    {
        std::vector<wxBitmapBundle> icons(svgs.size());
        std::ranges::transform(svgs, icons.begin(), [](const char* svg) { return MakeIcon(svg); });
        return icons;
    }
} // namespace ui::icons
