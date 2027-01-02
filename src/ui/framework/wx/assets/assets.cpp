#include "assets.hpp"

#include "core/utils/data_root.hpp"

#include <wx/log.h>
#include <wx/stdpaths.h>

namespace ui::framework::wx::assets
{
    std::filesystem::path find(const std::filesystem::path& relative)
    {
        // Wide strings so non-ASCII install paths survive on Windows.
        const std::filesystem::path executable(wxStandardPaths::Get().GetExecutablePath().ToStdWstring());
        return core::utils::findAssetFile(executable, relative);
    }

    wxImage picture(const std::filesystem::path& relative)
    {
        const auto path = find(relative);
        if (path.empty())
        {
            wxLogWarning("The picture %s was not found in assets/.", wxString(relative.wstring()));
            return {};
        }
        wxImage image(wxString(path.wstring()), wxBITMAP_TYPE_PNG);
        if (!image.IsOk())
            wxLogWarning("Unable to load the picture %s", wxString(path.wstring()));
        return image;
    }
} // namespace ui::framework::wx::assets
