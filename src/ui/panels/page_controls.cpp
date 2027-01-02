#include "page_controls.hpp"

#include "ui/framework/wx/flags/flags.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"
#include "ui/toolbars/printer_picker/printer_picker.hpp"

#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>

using ui::framework::wx::combineFlags;
using ui::framework::wx::locale::tr;
using ui::framework::wx::theme::Role;
using ui::framework::wx::theme::ThemeManager;

namespace ui::panels
{
    wxStaticText* addText(wxWindow* parent, wxSizer* layout, const wxString& text, int top)
    {
        auto* label = new wxStaticText(parent, wxID_ANY, text);
        label->Wrap(parent->FromDIP(kPageTextWidth));
        layout->AddSpacer(top);
        layout->Add(label, 0, combineFlags(wxLEFT, wxRIGHT), kPageGap);
        return label;
    }

    PageGroup addGroup(wxWindow* page, wxSizer* layout, const wxString& title)
    {
        PageGroup group{new wxPanel(page, wxID_ANY), new wxBoxSizer(wxVERTICAL)};
        ThemeManager::setRole(group.box, Role::Card);
        ThemeManager::setRole(addText(group.box, group.layout, title), Role::Heading);
        group.box->SetSizer(group.layout);
        layout->Add(group.box, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT, wxTOP), kPageGap);
        return group;
    }

    wxSpinCtrlDouble* makeField(wxWindow* parent, double smallest, double largest, double step, double value, unsigned digits)
    {
        auto* field = new wxSpinCtrlDouble(parent, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, smallest, largest, value, step);
        field->SetDigits(digits);
        return field;
    }

    wxString describePrinter(const application::service::ChosenPrinter& printer)
    {
        const wxString size = toolbars::describeVolume(printer.volume);
        return printer.known ? tr("toolbar.printer.used", {{"name", wxString::FromUTF8(printer.known->fullName())}, {"size", size}}) : tr("toolbar.printer.used_custom", {{"size", size}});
    }

    wxString toSavedText(double value)
    {
        return wxString::FromCDouble(value, 2);
    }
} // namespace ui::panels
