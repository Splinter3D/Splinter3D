#include "printer_picker.hpp"

#include "platform/settings/settings_registry.hpp"
#include "ui/framework/wx/flags/flags.hpp"
#include "ui/framework/wx/locale/locale.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/tglbtn.h>
#include <wx/tokenzr.h>

using application::service::BedShape;
using application::service::BuildVolume;
using application::service::ChosenPrinter;
using application::service::Printer;
using platform::settings::SettingsRegistry;
using ui::framework::wx::combineFlags;
using ui::framework::wx::locale::tr;

namespace ui::toolbars
{
    namespace
    {
        constexpr double kSmallest  = 10.0; // mm
        constexpr double kLargest   = 10000.0;
        constexpr int    kWidth     = 210; // DIPs: long names end in dots
        constexpr int    kNarrowest = 110; // in a narrow window

        // As short as it can be, with the decimals it has.
        wxString numberOf(double value)
        {
            wxString text = wxString::Format("%.2f", value);
            while (text.EndsWith("0"))
                text.RemoveLast();
            if (!text.empty() && !wxIsdigit(text.Last()))
                text.RemoveLast();
            return text;
        }

        // The same in the settings: always with a dot, whatever the language.
        std::string savedNumberOf(double value)
        {
            return wxString::FromCDouble(value, 2).utf8_string();
        }
    } // namespace

    wxString describeVolume(const BuildVolume& volume)
    {
        const wxString times = wxString::FromUTF8(" \u00D7 ");
        if (volume.shape == BedShape::Round)
            return wxString::FromUTF8("\u2300 ") + numberOf(volume.width) + times + numberOf(volume.height) + " mm";
        return numberOf(volume.width) + times + numberOf(volume.depth) + times + numberOf(volume.height) + " mm";
    }

    PrinterPicker::PrinterPicker(wxWindow* parent, application::service::PrinterCatalog printers)
        : wxPanel(parent, wxID_ANY)
        , printers_(std::move(printers))
    {
        wxArrayString names;
        names.Add(tr("toolbar.printer.custom"));
        for (const auto& each : printers_.printers())
            names.Add(wxString::FromUTF8(each.fullName()));
        printer_ = new wxChoice(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(kWidth, -1)), names);
        printer_->SetName(tr("toolbar.printer.title"));
        printer_->SetToolTip(tr("toolbar.printer.tooltip"));
        printer_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { onPicked(); });

        button_ = new wxToggleButton(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        button_->SetToolTip(tr("toolbar.printer.size_tooltip"));
        button_->Bind(wxEVT_TOGGLEBUTTON, [this](wxCommandEvent& event) { ShowSize(event.IsChecked()); });
        makeSizePanel();

        auto* layout = new wxBoxSizer(wxVERTICAL);
        layout->Add(printer_, 0, wxEXPAND);
        layout->Add(button_, 0, combineFlags(wxEXPAND, wxTOP), FromDIP(4));
        SetSizer(layout);
        restore();
    }

    void PrinterPicker::makeSizePanel()
    {
        size_              = new wxPanel(GetParent(), wxID_ANY);
        auto*      row     = new wxBoxSizer(wxHORIZONTAL);
        const auto addText = [&](const wxString& text, int after) { row->Add(new wxStaticText(size_, wxID_ANY, text), 0, combineFlags(wxALIGN_CENTER_VERTICAL, wxRIGHT), FromDIP(after)); };
        addText(tr("toolbar.printer.volume"), 20);
        constexpr std::array<const char*, 3> kAxes{"X", "Y", "Z"};
        for (std::size_t axis = 0; axis < kAxes.size(); ++axis)
        {
            addText(kAxes.at(axis), 4);
            const double usual = axis == 2 ? 250.0 : 220.0;
            auto*        field = new wxSpinCtrlDouble(size_, wxID_ANY, "", wxDefaultPosition, FromDIP(wxSize(86, -1)), wxSP_ARROW_KEYS, kSmallest, kLargest, usual, 1.0);
            field->SetDigits(2);
            field->Bind(wxEVT_SPINCTRLDOUBLE, [this](wxSpinDoubleEvent&) { onSizeEdited(); });
            row->Add(field, 0, combineFlags(wxALIGN_CENTER_VERTICAL, wxRIGHT), FromDIP(10));
            volume_.at(axis) = field;
        }
        addText("mm", 20);
        round_ = new wxCheckBox(size_, wxID_ANY, tr("toolbar.printer.round_bed"));
        round_->SetToolTip(tr("toolbar.printer.round_bed_tooltip"));
        round_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { onSizeEdited(); });
        row->Add(round_, 0, wxALIGN_CENTER_VERTICAL);
        auto* layout = new wxBoxSizer(wxVERTICAL);
        layout->Add(row, 0, wxALL, FromDIP(10));
        size_->SetSizer(layout);
        size_->Hide();
    }

    void PrinterPicker::restore()
    {
        const auto&         settings = SettingsRegistry::getInstance();
        const wxArrayString sizes    = wxStringTokenize(wxString::FromUTF8(settings.get(kPrinterVolumeSetting)), " ");
        for (std::size_t axis = 0; axis < volume_.size() && sizes.size() == volume_.size(); ++axis)
            if (double size = 0.0; sizes[axis].ToCDouble(&size))
                volume_.at(axis)->SetValue(std::clamp(size, kSmallest, kLargest));
        round_->SetValue(settings.get(kPrinterRoundBedSetting) == "1");

        const auto& all    = printers_.printers();
        const auto  picked = std::ranges::find(all, settings.get(kPrinterSetting), &Printer::id);
        printer_->SetSelection(picked == all.end() ? 0 : static_cast<int>(picked - all.begin()) + 1);
        showSizeOf();
    }

    void PrinterPicker::save() const
    {
        auto&          settings = SettingsRegistry::getInstance();
        const Printer* picked   = known();
        settings.set(kPrinterSetting, picked != nullptr ? picked->id : std::string());
        settings.set(kPrinterVolumeSetting, savedNumberOf(volume_[0]->GetValue()) + " " + savedNumberOf(volume_[1]->GetValue()) + " " + savedNumberOf(volume_[2]->GetValue()));
        settings.set(kPrinterRoundBedSetting, round_->GetValue() ? "1" : "0");
    }

    const Printer* PrinterPicker::known() const
    {
        const int row = printer_->GetSelection();
        return row > 0 ? &printers_.printers().at(static_cast<std::size_t>(row) - 1) : nullptr;
    }

    void PrinterPicker::TakeRoom(int room)
    {
        SetMinSize(wxSize(std::clamp(GetEffectiveMinSize().x + room, FromDIP(kNarrowest), FromDIP(kWidth)), -1));
    }

    ChosenPrinter PrinterPicker::GetChosen() const
    {
        if (const Printer* picked = known())
            return {picked->volume, *picked};
        BuildVolume volume;
        volume.width  = volume_[0]->GetValue();
        volume.depth  = volume_[1]->GetValue();
        volume.height = volume_[2]->GetValue();
        volume.shape  = round_->GetValue() ? BedShape::Round : BedShape::Rectangular;
        return {volume, std::nullopt};
    }

    void PrinterPicker::showSizeOf()
    {
        if (const Printer* picked = known())
        {
            volume_[0]->SetValue(picked->volume.width);
            volume_[1]->SetValue(picked->volume.depth);
            volume_[2]->SetValue(picked->volume.height);
            round_->SetValue(picked->volume.shape == BedShape::Round);
        }
        volume_[1]->Enable(!round_->GetValue()); // as deep as it is wide
        button_->SetLabel(describeVolume(GetChosen().volume));
    }

    void PrinterPicker::onPicked()
    {
        showSizeOf();
        tell();
        if (known() == nullptr)
            ShowSize(true); // it is for the user to say
    }

    void PrinterPicker::onSizeEdited()
    {
        printer_->SetSelection(0); // no longer that of the catalog
        if (round_->GetValue())
            volume_[1]->SetValue(volume_[0]->GetValue());
        showSizeOf();
        tell();
    }

    void PrinterPicker::tell()
    {
        save();
        if (on_changed_)
            on_changed_(GetChosen());
    }

    void PrinterPicker::ShowSize(bool shown)
    {
        button_->SetValue(shown);
        if (size_->IsShown() == shown)
            return;
        size_->Show(shown);
        if (on_size_shown_)
            on_size_shown_(shown);
    }

    void PrinterPicker::SetOnChanged(std::function<void(const ChosenPrinter&)> callback)
    {
        on_changed_ = std::move(callback);
    }

    void PrinterPicker::SetOnSizeShown(std::function<void(bool)> callback)
    {
        on_size_shown_ = std::move(callback);
    }
} // namespace ui::toolbars
