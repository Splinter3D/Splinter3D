#include "force_dialog.hpp"

#include "ui/framework/wx/flags/flags.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"
#include "ui/panels/page_controls.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/numformatter.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>

using application::service::kForceDirections;
using application::service::ModelLoads;
using ui::framework::wx::combineFlags;
using ui::framework::wx::locale::tr;
using ui::framework::wx::theme::Role;
using ui::framework::wx::theme::ThemeManager;

namespace ui::panels
{
    namespace
    {
        constexpr int kMargin = 2 * kPageGap;
    } // namespace

    wxArrayString forceDirectionNames()
    {
        constexpr std::array<const char*, kForceDirections.size()> kNames{"down", "up", "into", "out_of", "left", "right", "front", "back"};
        wxArrayString                                              names;
        for (const char* name : kNames)
            names.Add(tr(std::string("section.loads.directions.") + name));
        return names;
    }

    ForceDialog::ForceDialog(wxWindow* parent, const ModelLoads::Row& force)
        : wxDialog(parent, wxID_ANY, tr("section.loads.edit.title"))
    {
        auto* layout = new wxBoxSizer(wxVERTICAL);
        addFields(layout, force);
        addButtons(layout);
        SetSizerAndFit(layout);
        ThemeManager::get().apply(this);
        CentreOnParent();
        newtons_->SetFocus();
        newtons_->SetSelection(-1, -1); // ready to be typed over
    }

    void ForceDialog::addFields(wxSizer* layout, const ModelLoads::Row& force)
    {
        auto* grid = new wxFlexGridSizer(2, kPageGap, kPageGap);
        grid->AddGrowableCol(1);
        grid->Add(new wxStaticText(this, wxID_ANY, tr("section.loads.direction")), 0, wxALIGN_CENTER_VERTICAL);
        wxArrayString directions = forceDirectionNames();
        if (!force.way)
            directions.Add(tr("section.loads.edit.as_is")); // its model was turned since
        direction_ = new wxChoice(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, directions);
        direction_->SetSelection(static_cast<int>(force.way ? static_cast<std::size_t>(*force.way) : kForceDirections.size()));
        grid->Add(direction_, 0, wxEXPAND);

        grid->Add(new wxStaticText(this, wxID_ANY, tr("section.loads.newtons")), 0, wxALIGN_CENTER_VERTICAL);
        newtons_ = makeField(this, kWeakestForce, kStrongestForce, 5.0, force.newtons, 1);
        newtons_->SetToolTip(tr("section.loads.edit.newtons_tooltip"));
        grid->Add(newtons_, 0, wxEXPAND);
        layout->Add(grid, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT, wxTOP), kMargin);
    }

    void ForceDialog::addButtons(wxSizer* layout)
    {
        auto* row  = new wxBoxSizer(wxHORIZONTAL);
        auto* move = new wxButton(this, wxID_ANY, tr("section.loads.edit.move"));
        move->SetToolTip(tr("section.loads.edit.move_tooltip"));
        move->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            is_moved_ = true;
            EndModal(wxID_OK);
        });
        row->Add(move, 0, wxALIGN_CENTER_VERTICAL);
        row->AddSpacer(3 * kPageGap);
        row->AddStretchSpacer();

        auto* answers = new wxStdDialogButtonSizer(); // in the order of the system
        auto* apply   = new wxButton(this, wxID_OK, tr("section.loads.edit.apply"));
        ThemeManager::setRole(apply, Role::Primary);
        apply->SetDefault();
        answers->AddButton(apply);
        answers->AddButton(new wxButton(this, wxID_CANCEL, tr("section.loads.edit.cancel")));
        answers->Realize();
        row->Add(answers, 0, wxALIGN_CENTER_VERTICAL);
        layout->Add(row, 0, combineFlags(wxEXPAND, wxALL), kMargin);
    }

    ForceEdit ForceDialog::GetEdit() const
    {
        ForceEdit  edit{.way = std::nullopt, .newtons = newtons_->GetValue(), .isMoved = is_moved_};
        const auto way = static_cast<std::size_t>(std::max(direction_->GetSelection(), 0));
        if (way < kForceDirections.size())
            edit.way = kForceDirections.at(way);
        // What was typed only counts once the field is left: Enter does not leave it.
        if (double typed = 0.0; wxNumberFormatter::FromString(newtons_->GetTextValue(), &typed))
            edit.newtons = std::clamp(typed, kWeakestForce, kStrongestForce);
        return edit;
    }
} // namespace ui::panels
