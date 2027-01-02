#include "print_panel.hpp"

#include "platform/settings/settings_registry.hpp"
#include "ui/framework/wx/flags/flags.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"
#include "ui/panels/page_controls.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <numeric>
#include <string>
#include <utility>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/filename.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/wrapsizer.h>

using application::service::GcodeObstacle;
using application::service::kInfillPatternIds;
using application::service::kPrintMaterials;
using application::service::kSlicerIds;
using application::service::PrintMaterial;
using application::service::PrintSettings;
using application::service::Slicer;
using platform::settings::SettingsRegistry;
using ui::framework::wx::combineFlags;
using ui::framework::wx::locale::tr;
using ui::framework::wx::theme::Role;
using ui::framework::wx::theme::ThemeManager;

namespace ui::panels
{
    namespace
    {
        constexpr int kGap = kPageGap;

        int whole(const wxSpinCtrlDouble& field)
        {
            return static_cast<int>(std::lround(field.GetValue()));
        }

        wxFlexGridSizer* addGrid(wxSizer* layout)
        {
            auto* grid = new wxFlexGridSizer(2, kGap / 2, kGap);
            grid->AddGrowableCol(1);
            layout->AddSpacer(kGap / 2);
            layout->Add(grid, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kGap);
            return grid;
        }

        void addRow(wxFlexGridSizer* grid, const wxString& label, wxWindow* field)
        {
            auto* name = new wxStaticText(field->GetParent(), wxID_ANY, label);
            name->MoveBeforeInTabOrder(field);
            grid->Add(name, 0, wxALIGN_CENTER_VERTICAL);
            grid->Add(field, 0, wxEXPAND);
        }

        wxString describe(const application::service::PrintEstimate& estimate)
        {
            const auto minutes = std::lround(estimate.seconds / 60.0);
            wxString   text    = tr("print.sliced", {{"layers", std::to_string(estimate.layers)},
                                                     {"hours", std::to_string(minutes / 60)},
                                                     {"minutes", std::to_string(minutes % 60)},
                                                     {"grams", std::to_string(std::lround(estimate.grams))}});
            if (const double lost = estimate.lostShare(); lost >= application::service::kLostWorthTelling)
                text = tr("print.too_thin", {{"percent", std::to_string(std::lround(lost * 100.0))}}) + "\n" + text;
            return text;
        }
    } // namespace

    PrintPanel::PrintPanel(wxWindow* parent, application::service::ChosenPrinter printer, Actions actions)
        : wxScrolledWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL)
        , actions_(std::move(actions))
        , printer_(std::move(printer))
    {
        SetMinSize(wxSize(kPageWidth, -1));
        SetScrollRate(0, 10);
        auto* layout = new wxBoxSizer(wxVERTICAL);
        ThemeManager::setRole(addText(this, layout, tr("print.title")), Role::Heading);
        ThemeManager::setRole(addText(this, layout, tr("print.note"), kGap / 2), Role::Muted);
        printerText_ = addText(this, layout, "");

        const auto [box, group] = addGroup(this, layout, tr("print.slicer.title"));
        wxArrayString slicers;
        for (const auto id : kSlicerIds)
            slicers.Add(tr("print.slicer." + std::string(id)));
        slicer_ = new wxChoice(box, wxID_ANY, wxDefaultPosition, wxSize(1, -1), slicers);
        slicer_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
            showChoices();
            onChanged();
        });
        group->AddSpacer(kGap / 2);
        group->Add(slicer_, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kGap);
        obstacle_ = addText(box, group, "", kGap / 2);
        group->AddSpacer(kGap);

        addQualityControls(layout);
        addMachineControls(layout);

        save_ = new wxButton(this, wxID_ANY, tr("print.save"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        save_->SetToolTip(tr("print.save_tooltip"));
        ThemeManager::setRole(save_, Role::Primary);
        save_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (actions_.save)
                actions_.save(GetSettings());
        });
        preview_ = new wxButton(this, wxID_ANY, tr("print.preview"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        preview_->SetToolTip(tr("print.preview_tooltip"));
        preview_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (!actions_.preview)
                return;
            if (actions_.changed)
                actions_.changed(); // what is shown now
            say(tr("print.slicing"));
            isAboutSliced_ = true;
            actions_.preview(GetSettings());
        });
        // Wraps: long translations go to the next line instead of widening the dock.
        auto* buttons = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
        buttons->Add(preview_, 0, combineFlags(wxRIGHT, wxBOTTOM), kGap / 2);
        buttons->Add(save_, 0, combineFlags(wxRIGHT, wxBOTTOM), kGap / 2);
        layout->Add(buttons, 0, combineFlags(wxEXPAND, wxALL), kGap);
        result_ = addText(this, layout, "", 0);
        layout->AddSpacer(kGap);
        SetSizer(layout);

        restore();
        showChoices();
        SetTargetCount(0);
    }

    void PrintPanel::addQualityControls(wxSizer* page)
    {
        const auto [box, layout] = addGroup(this, page, tr("print.quality.title"));
        quality_                 = box;
        auto*      grid          = addGrid(layout);
        const auto add           = [&](const char* label, double smallest, double largest, double step, double value, unsigned digits) {
            auto* field = makeField(box, smallest, largest, step, value, digits);
            field->Bind(wxEVT_SPINCTRLDOUBLE, [this](wxSpinDoubleEvent&) { onChanged(); });
            addRow(grid, tr(label), field);
            return field;
        };
        const PrintSettings usual;
        layer_  = add("print.quality.layer", 0.04, 1.2, 0.04, usual.layer, 2);
        walls_  = add("print.quality.walls", 1, 50, 1, usual.walls, 0);
        infill_ = add("print.quality.infill", 0, 100, 5, usual.infill, 0);
        infill_->SetToolTip(tr("print.quality.infill_tooltip"));
        wxArrayString patterns;
        for (const auto id : kInfillPatternIds)
            patterns.Add(tr("print.quality.patterns." + std::string(id)));
        pattern_ = new wxChoice(box, wxID_ANY, wxDefaultPosition, wxSize(1, -1), patterns);
        pattern_->SetToolTip(tr("print.quality.pattern_tooltip"));
        pattern_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { onChanged(); });
        addRow(grid, tr("print.quality.pattern"), pattern_);

        const auto addBox = [&](const char* label, const char* tooltip) {
            auto* check = new wxCheckBox(box, wxID_ANY, tr(label));
            check->SetToolTip(tr(tooltip));
            check->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { onChanged(); });
            layout->Add(check, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);
            return check;
        };
        supports_ = addBox("print.quality.supports", "print.quality.supports_tooltip");
        brim_     = addBox("print.quality.brim", "print.quality.brim_tooltip");
        layout->AddSpacer(kGap);
    }

    void PrintPanel::addMachineControls(wxSizer* page)
    {
        const auto [box, layout] = addGroup(this, page, tr("print.machine.title"));
        machineBox_              = box;
        machine_                 = new wxCheckBox(box, wxID_ANY, tr("print.machine.set_up"));
        machine_->SetToolTip(tr("print.machine.set_up_tooltip"));
        machine_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
            showChoices();
            onChanged();
        });
        layout->Add(machine_, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);
        machineNote_ = addText(box, layout, tr("print.machine.note"), kGap / 2);
        ThemeManager::setRole(machineNote_, Role::Muted);

        auto*         grid = addGrid(layout);
        wxArrayString materials;
        for (const auto& material : kPrintMaterials)
            materials.Add(wxString::FromUTF8(std::string(material.id)));
        material_ = new wxChoice(box, wxID_ANY, wxDefaultPosition, wxSize(1, -1), materials);
        material_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { onMaterialPicked(); });
        addRow(grid, tr("print.machine.material"), material_);
        const auto add = [&](const char* label, double smallest, double largest, double step, double value, unsigned digits) {
            auto* field = makeField(box, smallest, largest, step, value, digits);
            field->Bind(wxEVT_SPINCTRLDOUBLE, [this](wxSpinDoubleEvent&) { onChanged(); });
            addRow(grid, tr(label), field);
            return field;
        };
        nozzle_         = add("print.machine.nozzle", 0.1, 2.0, 0.1, PrintSettings::Machine().nozzle, 2);
        temperature_    = add("print.machine.temperature", 150, 500, 5, kPrintMaterials.front().nozzle, 0);
        bedTemperature_ = add("print.machine.bed", 0, 200, 5, kPrintMaterials.front().bed, 0);
        layout->AddSpacer(kGap);
    }

    PrintSettings PrintPanel::GetSettings() const
    {
        PrintSettings settings;
        settings.slicer   = static_cast<Slicer>(slicer_->GetSelection());
        settings.volume   = printer_.volume;
        settings.layer    = layer_->GetValue();
        settings.walls    = whole(*walls_);
        settings.infill   = whole(*infill_);
        settings.pattern  = static_cast<application::service::InfillPattern>(pattern_->GetSelection());
        settings.supports = supports_->GetValue();
        settings.brim     = brim_->GetValue();
        if (machine_->GetValue() || isSlicedHere())
        {
            PrintMaterial material = kPrintMaterials.at(static_cast<std::size_t>(material_->GetSelection()));
            material.nozzle        = whole(*temperature_);
            material.bed           = whole(*bedTemperature_);
            settings.machine       = PrintSettings::Machine{nozzle_->GetValue(), material};
        }
        return settings;
    }

    void PrintPanel::SetTargetCount(std::size_t models)
    {
        models_ = models;
        enableButtons();
    }

    void PrintPanel::enableButtons()
    {
        const bool canBePrinted = !isSlicedHere() || gcodeObstacle(printer_) != GcodeObstacle::Resin;
        save_->Enable(models_ > 0 && canBePrinted);
        preview_->Enable(models_ > 0 && canBePrinted);
    }

    void PrintPanel::UsePrinter(application::service::ChosenPrinter printer)
    {
        printer_ = std::move(printer);
        showPrinter();
        onChanged();
    }

    void PrintPanel::showPrinter()
    {
        const int  width    = FromDIP(kPageTextWidth);
        const auto obstacle = isSlicedHere() ? gcodeObstacle(printer_) : GcodeObstacle::None;
        printerText_->SetLabelText(describePrinter(printer_));
        printerText_->Wrap(width);
        obstacle_->Show(obstacle != GcodeObstacle::None);
        if (obstacle != GcodeObstacle::None)
        {
            obstacle_->SetLabelText(tr(obstacle == GcodeObstacle::Resin ? "print.obstacle.resin" : "print.obstacle.own_files", {{"printer", wxString::FromUTF8(printer_.known->fullName())}}));
            obstacle_->Wrap(width);
        }
        enableButtons();
        FitInside();
        Layout();
    }

    void PrintPanel::onChanged()
    {
        save();
        say("");
        if (actions_.changed)
            actions_.changed();
    }

    void PrintPanel::say(const wxString& text)
    {
        isAboutSliced_ = false;
        result_->SetLabelText(text);
        result_->Wrap(FromDIP(kPageTextWidth));
        FitInside();
    }

    void PrintPanel::ShowSliced(const application::service::SlicedPrint* print, const std::string& why)
    {
        if (print != nullptr)
            say(describe(print->estimate()));
        else
            say(why.empty() ? wxString() : tr("print.not_sliced", {{"reason", why}}));
        isAboutSliced_ = print != nullptr;
    }

    void PrintPanel::ForgetSliced()
    {
        if (isAboutSliced_)
            say("");
    }

    void PrintPanel::ShowResult(const application::tasks::PrintReport& report)
    {
        wxString text = tr("print.saved", {{"models", std::to_string(report.models)}, {"plates", std::to_string(report.files.size())}});
        if (report.estimate)
            text = describe(*report.estimate) + "\n" + text;
        say(std::accumulate(report.files.begin(), report.files.end(), text, [](const wxString& sum, const auto& file) { return sum + "\n" + wxFileName(wxString(file.native())).GetFullName(); }));
    }

    void PrintPanel::restore()
    {
        const auto& settings = SettingsRegistry::getInstance();
        const auto  fill     = [&](const char* key, wxSpinCtrlDouble* field) {
            if (double value = 0.0; wxString::FromUTF8(settings.get(key)).ToCDouble(&value))
                field->SetValue(value);
        };
        fill(kPrintLayerSetting, layer_);
        fill(kPrintWallsSetting, walls_);
        fill(kPrintInfillSetting, infill_);
        fill(kPrintNozzleSetting, nozzle_);
        fill(kPrintTemperatureSetting, temperature_);
        fill(kPrintBedTemperatureSetting, bedTemperature_);
        supports_->SetValue(settings.get(kPrintSupportsSetting) == "1");
        brim_->SetValue(settings.get(kPrintBrimSetting) == "1");
        machine_->SetValue(settings.get(kPrintMachineSetting) == "1");
        const auto slicer = std::ranges::find(kSlicerIds, settings.get(kPrintSlicerSetting));
        slicer_->SetSelection(slicer == kSlicerIds.end() ? 0 : static_cast<int>(slicer - kSlicerIds.begin()));
        const auto pattern = std::ranges::find(kInfillPatternIds, settings.get(kPrintPatternSetting));
        pattern_->SetSelection(pattern == kInfillPatternIds.end() ? 0 : static_cast<int>(pattern - kInfillPatternIds.begin()));
        const auto material = std::ranges::find(kPrintMaterials, settings.get(kPrintMaterialSetting), &PrintMaterial::id);
        material_->SetSelection(material == kPrintMaterials.end() ? 0 : static_cast<int>(material - kPrintMaterials.begin()));
    }

    void PrintPanel::save() const
    {
        auto&      settings = SettingsRegistry::getInstance();
        const auto keep     = [&](const char* key, const wxSpinCtrlDouble* field) { settings.set(key, toSavedText(field->GetValue()).utf8_string()); };
        keep(kPrintLayerSetting, layer_);
        keep(kPrintWallsSetting, walls_);
        keep(kPrintInfillSetting, infill_);
        keep(kPrintNozzleSetting, nozzle_);
        keep(kPrintTemperatureSetting, temperature_);
        keep(kPrintBedTemperatureSetting, bedTemperature_);
        settings.set(kPrintSupportsSetting, supports_->GetValue() ? "1" : "0");
        settings.set(kPrintBrimSetting, brim_->GetValue() ? "1" : "0");
        settings.set(kPrintMachineSetting, machine_->GetValue() ? "1" : "0");
        settings.set(kPrintSlicerSetting, std::string(kSlicerIds.at(static_cast<std::size_t>(slicer_->GetSelection()))));
        settings.set(kPrintPatternSetting, std::string(kInfillPatternIds.at(static_cast<std::size_t>(pattern_->GetSelection()))));
        settings.set(kPrintMaterialSetting, std::string(kPrintMaterials.at(static_cast<std::size_t>(material_->GetSelection())).id));
    }

    bool PrintPanel::isSlicedHere() const
    {
        return static_cast<Slicer>(slicer_->GetSelection()) == Slicer::Splinter3D;
    }

    void PrintPanel::showChoices()
    {
        const bool takesSettings = static_cast<Slicer>(slicer_->GetSelection()) != Slicer::Any;
        for (wxWindow* const control : std::initializer_list<wxWindow*>{layer_, walls_, infill_, pattern_, supports_, brim_})
            control->Enable(takesSettings);
        machine_->Enable(takesSettings && !isSlicedHere()); // always set up then
        for (wxWindow* const control : std::initializer_list<wxWindow*>{material_, nozzle_, temperature_, bedTemperature_})
            control->Enable(takesSettings && (machine_->GetValue() || isSlicedHere()));
        save_->SetLabel(tr(isSlicedHere() ? "print.save_gcode" : "print.save"));
        save_->SetMinSize(save_->GetBestSize());
        preview_->Show(isSlicedHere());
        machineNote_->Show(!isSlicedHere()); // nothing to leave off then
        showPrinter();
    }

    void PrintPanel::onMaterialPicked()
    {
        const PrintMaterial& material = kPrintMaterials.at(static_cast<std::size_t>(material_->GetSelection()));
        temperature_->SetValue(material.nozzle);
        bedTemperature_->SetValue(material.bed);
        onChanged();
    }
} // namespace ui::panels
