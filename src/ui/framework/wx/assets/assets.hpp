#pragma once

#include <filesystem>
#include <wx/image.h>

namespace ui::framework::wx::assets
{
    /** @brief Where a file of assets/ is ("icons/logo.png"), beside the program or in the sources; empty if nowhere. */
    [[nodiscard]] std::filesystem::path find(const std::filesystem::path& relative);

    /** @brief A PNG picture of assets/; not ok (and logged) if it is not there or can't be read. */
    [[nodiscard]] wxImage picture(const std::filesystem::path& relative);
} // namespace ui::framework::wx::assets
