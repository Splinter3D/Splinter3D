#pragma once

#include <vector>
#include <wx/bmpbndl.h>

namespace ui::icons
{
    constexpr int svgIconSize     = 18;
    constexpr int svgIconColWidth = 36;

    // Indexes of the list icons (see ListIcons()).
    inline constexpr int IconEye    = 0;
    inline constexpr int IconEyeOff = 1;
    inline constexpr int IconTrash  = 2;
    inline constexpr int IconCount  = 3;

    // Standalone icons (not in the image list): pass to MakeIcon().
    inline constexpr const char* modelsSvg =
        "<path d='M21 8a2 2 0 0 0-1-1.73l-7-4a2 2 0 0 0-2 0l-7 4A2 2 0 0 0 3 8v8a2 2 0 0 0 1 1.73l7 4a2 2 0 0 0 2 0l7-4A2 2 0 0 0 21 16Z'/>"
        "<path d='m3.3 7 8.7 5 8.7-5'/><path d='M12 22V12'/>";
    inline constexpr const char* tasksSvg =
        "<path d='m3 17 2 2 4-4'/><path d='m3 7 2 2 4-4'/>"
        "<path d='M13 6h8'/><path d='M13 12h8'/><path d='M13 18h8'/>";
    inline constexpr const char* settingsSvg =
        "<path d='M21 4h-7M10 4H3M21 12h-9M8 12H3M21 20h-5M12 20H3'/>"
        "<path d='M14 2v4M8 10v4M16 18v4'/>";
    inline constexpr const char* sectionSvg =
        "<circle cx='6' cy='6' r='3'/><path d='M8.12 8.12 12 12'/><path d='M20 4 8.12 15.88'/>"
        "<circle cx='6' cy='18' r='3'/><path d='M14.8 14.8 20 20'/>";
    inline constexpr const char* editSvg =
        "<path d='M4 10 12 6l8 4-8 4z'/><path d='M4 10v8l8 4 8-4v-8M12 14v8'/>"
        "<path d='M12 1v5M9.5 3.5h5'/>";
    inline constexpr const char* printSvg =
        "<path d='M4 3h16v4H4zM8 7v3l4 3 4-3V7'/><path d='M12 13v3'/>"
        "<path d='M3 21h18M8 21v-2h8v2'/>";
    inline constexpr const char* undoSvg =
        "<path d='M9 14 4 9l5-5'/><path d='M4 9h10.5a5.5 5.5 0 0 1 0 11H11'/>";
    inline constexpr const char* redoSvg =
        "<path d='m15 14 5-5-5-5'/><path d='M20 9H9.5a5.5 5.5 0 0 0 0 11H13'/>";

    inline constexpr const char* moveSvg =
        "<path d='M12 2v20M2 12h20'/><path d='m9 5 3-3 3 3M9 19l3 3 3-3M5 9l-3 3 3 3M19 9l3 3-3 3'/>";
    inline constexpr const char* rotateSvg =
        "<path d='M21 12a9 9 0 1 1-9-9c2.52 0 4.93 1 6.74 2.74L21 8'/><path d='M21 3v5h-5'/>";
    inline constexpr const char* scaleSvg =
        "<path d='M15 3h6v6M21 3l-7 7M9 21H3v-6M3 21l7-7'/>";
    inline constexpr const char* paintSvg =
        "<path d='m9.06 11.9 8.07-8.06a2.85 2.85 0 1 1 4.03 4.03l-8.06 8.08'/>"
        "<path d='M7.07 14.94c-1.66 0-3 1.35-3 3.02 0 1.33-2.5 1.52-2 2.02 1.08 1.1 2.49 2.02 4 2.02 2.2 0 4-1.8 4-4.04a3.01 3.01 0 0 0-3-3.02z'/>";
    inline constexpr const char* workshopSvg =
        "<path d='M3 21V8l9-5 9 5v13'/><path d='M6.5 21v-9h11v9'/><path d='M6.5 16.5h11'/>";

    // What a video player has.
    inline constexpr const char* playSvg     = "<path d='M7 4v16l13-8z'/>";
    inline constexpr const char* pauseSvg    = "<path d='M8 4v16M16 4v16'/>";
    inline constexpr const char* previousSvg = "<path d='M19 5v14L9 12zM5 5v14'/>";
    inline constexpr const char* nextSvg     = "<path d='M5 5v14l10-7zM19 5v14'/>";
    inline constexpr const char* loopSvg     = "<path d='m17 2 4 4-4 4'/><path d='M3 11v-1a4 4 0 0 1 4-4h14'/><path d='m7 22-4-4 4-4'/><path d='M21 13v1a4 4 0 0 1-4 4H3'/>";
    inline constexpr const char* closeSvg    = "<path d='M18 6 6 18M6 6l12 12'/>";

    /** @brief The icon at size DIPs, sharp at any display scale. */
    wxBitmapBundle MakeIcon(const char* pathsSvg, int size = svgIconSize);
    /** @brief The list icons, indexed by IconIndex (for wxListCtrl::SetSmallImages). */
    std::vector<wxBitmapBundle> ListIcons();
} // namespace ui::icons
