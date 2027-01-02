#pragma once

#include "ui/framework/wx/locale/locale.hpp"

#include <wx/combobox.h>

namespace ui::toolbars
{
    /** @brief The list a tool's fields start with: the models it can act on, "All models" first. */
    [[nodiscard]] inline wxComboBox* makeTargetList(wxWindow* parent)
    {
        constexpr int kWidth = 160;
        auto*         list   = new wxComboBox(parent, wxID_ANY, "", wxDefaultPosition, wxSize(parent->FromDIP(kWidth), -1), 0, nullptr, wxCB_READONLY);
        list->Append(ui::framework::wx::locale::tr("toolbar.transform.all_models"));
        list->SetSelection(0);
        return list;
    }
} // namespace ui::toolbars
