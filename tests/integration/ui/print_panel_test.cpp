#include "platform/settings/settings_registry.hpp"
#include "support/wx_helpers.hpp"
#include "ui/panels/print_panel/print_panel.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>

using application::service::BuildVolume;
using application::service::kPrintMaterials;
using application::service::PrintSettings;
using application::service::Slicer;
using Catch::Approx;
using platform::settings::SettingsRegistry;
using tests::support::findDescendants;
using tests::support::ScopedFrame;
using ui::panels::PrintPanel;

namespace
{
    struct PrintPanelFixture
    {
        ScopedFrame<>              frame{nullptr, wxID_ANY, "PrintPanel test", wxDefaultPosition, wxSize(400, 700)};
        PrintPanel*                panel = nullptr;
        std::vector<PrintSettings> saved;
        std::vector<PrintSettings> previewed;
        int                        changes = 0;

        PrintPanelFixture()
        {
            forget();
            build();
        }

        ~PrintPanelFixture()
        {
            forget();
        }

        PrintPanelFixture(const PrintPanelFixture&)            = delete;
        PrintPanelFixture& operator=(const PrintPanelFixture&) = delete;
        PrintPanelFixture(PrintPanelFixture&&)                 = delete;
        PrintPanelFixture& operator=(PrintPanelFixture&&)      = delete;

        static void forget()
        {
            for (const char* key : {ui::panels::kPrintSlicerSetting, ui::panels::kPrintLayerSetting, ui::panels::kPrintWallsSetting, ui::panels::kPrintInfillSetting, ui::panels::kPrintPatternSetting,
                                    ui::panels::kPrintSupportsSetting, ui::panels::kPrintBrimSetting, ui::panels::kPrintMachineSetting, ui::panels::kPrintMaterialSetting,
                                    ui::panels::kPrintNozzleSetting, ui::panels::kPrintTemperatureSetting, ui::panels::kPrintBedTemperatureSetting})
                SettingsRegistry::getInstance().reset(key);
        }

        void build()
        {
            if (panel != nullptr)
                panel->Destroy();
            panel = new PrintPanel(frame.get(), {BuildVolume{.width = 180, .depth = 170, .height = 160}, std::nullopt},
                                   {.save    = [this](const PrintSettings& settings) { saved.push_back(settings); },
                                    .preview = [this](const PrintSettings& settings) { previewed.push_back(settings); },
                                    .changed = [this] { ++changes; }});
            frame->Show();
        }

        template <typename Control>
        Control* control(std::size_t index) const
        {
            return findDescendants<Control>(panel).at(index);
        }

        static void press(wxButton* button)
        {
            wxCommandEvent click(wxEVT_BUTTON, button->GetId());
            click.SetEventObject(button);
            button->HandleWindowEvent(click);
        }

        // What the page says last, on one line.
        wxString said() const
        {
            wxString text = findDescendants<wxStaticText>(panel).back()->GetLabelText();
            text.Replace("\n", " ");
            return text;
        }

        static void pick(wxChoice* choice, int row)
        {
            choice->SetSelection(row);
            wxCommandEvent event(wxEVT_CHOICE, choice->GetId());
            event.SetEventObject(choice);
            event.SetInt(row);
            choice->HandleWindowEvent(event);
        }

        static void tick(wxCheckBox* box, bool on)
        {
            box->SetValue(on);
            wxCommandEvent event(wxEVT_CHECKBOX, box->GetId());
            event.SetEventObject(box);
            event.SetInt(on ? 1 : 0);
            box->HandleWindowEvent(event);
        }

        static void type(wxSpinCtrlDouble* field, double value)
        {
            field->SetValue(value);
            wxSpinDoubleEvent event(wxEVT_SPINCTRLDOUBLE, field->GetId(), value);
            event.SetEventObject(field);
            field->HandleWindowEvent(event);
        }
    };
} // namespace

TEST_CASE_METHOD(PrintPanelFixture, "PrintPanel: starts with what suits most prints", "[integration][ui][print_panel]")
{
    const auto settings = panel->GetSettings();
    CHECK(settings.slicer == Slicer::PrusaSlicer);
    CHECK(settings.volume.depth == 170.0);
    CHECK(settings.layer == Approx(0.2));
    CHECK(settings.walls == 3);
    CHECK(settings.infill == 20);
    CHECK_FALSE(settings.supports);
    CHECK_FALSE(settings.brim);
    CHECK_FALSE(settings.machine.has_value()); // the slicer keeps its own

    auto* save = control<wxButton>(0);
    CHECK_FALSE(save->IsEnabled());
    panel->SetTargetCount(2);
    CHECK(save->IsEnabled());
    press(save);
    CHECK(saved.size() == 1);
    CHECK_FALSE(control<wxButton>(1)->IsShown()); // what another slicer would print is not known here
}

TEST_CASE_METHOD(PrintPanelFixture, "PrintPanel: remembers what it was set to", "[integration][ui][print_panel][settings]")
{
    auto* slicer   = control<wxChoice>(0);
    auto* material = control<wxChoice>(2);
    pick(slicer, 1);
    type(control<wxSpinCtrlDouble>(0), 0.12);
    type(control<wxSpinCtrlDouble>(1), 5);
    REQUIRE(control<wxChoice>(1)->GetCount() == application::service::kInfillPatternIds.size());
    CHECK(panel->GetSettings().pattern == application::service::InfillPattern::Lines);
    pick(control<wxChoice>(1), 5);
    tick(control<wxCheckBox>(0), true);
    CHECK_FALSE(material->IsEnabled());
    tick(control<wxCheckBox>(2), true); // the printer and the filament too
    CHECK(material->IsEnabled());
    pick(material, 1);
    CHECK(panel->GetSettings().machine->material.nozzle == kPrintMaterials[1].nozzle); // what suits it
    CHECK(panel->GetSettings().machine->material.bed == kPrintMaterials[1].bed);
    type(control<wxSpinCtrlDouble>(4), 235);

    build();
    const auto settings = panel->GetSettings();
    CHECK(settings.slicer == Slicer::BambuStudio);
    CHECK(settings.layer == Approx(0.12));
    CHECK(settings.walls == 5);
    CHECK(settings.pattern == application::service::InfillPattern::Gyroid);
    CHECK(settings.supports);
    REQUIRE(settings.machine.has_value());
    CHECK(settings.machine->material.id == "PETG");
    CHECK(settings.machine->material.nozzle == 235);

    // Another slicer only takes colours: nothing else can be set.
    pick(control<wxChoice>(0), 2);
    CHECK_FALSE(control<wxSpinCtrlDouble>(0)->IsEnabled());
    CHECK_FALSE(control<wxChoice>(2)->IsEnabled());
    CHECK(panel->GetSettings().slicer == Slicer::Any);
}

TEST_CASE_METHOD(PrintPanelFixture, "PrintPanel: slices here, for a printer it always sets up", "[integration][ui][print_panel]")
{
    const wxString forSlicers = control<wxButton>(0)->GetLabel();
    pick(control<wxChoice>(0), 3);
    CHECK(control<wxButton>(0)->GetLabel() != forSlicers);
    CHECK_FALSE(control<wxCheckBox>(2)->IsEnabled());
    CHECK(control<wxChoice>(2)->IsEnabled());
    CHECK(control<wxSpinCtrlDouble>(0)->IsEnabled());
    const auto settings = panel->GetSettings();
    CHECK(settings.slicer == Slicer::Splinter3D);
    REQUIRE(settings.machine.has_value());
    CHECK(settings.machine->material.id == "PLA");

    panel->ShowResult({{"part.gcode"}, 1, application::service::PrintEstimate{.layers = 120, .seconds = 7500.0, .grams = 42.0, .area = 100.0, .lost = 25.0}});
    const wxString text = findDescendants<wxStaticText>(panel).back()->GetLabel();
    for (const char* part : {"120", "42", "25", "part.gcode"})
        CHECK(text.Contains(part));

    pick(control<wxChoice>(0), 0);
    CHECK(control<wxButton>(0)->GetLabel() == forSlicers);
    CHECK_FALSE(panel->GetSettings().machine.has_value());
}

TEST_CASE_METHOD(PrintPanelFixture, "PrintPanel: has layers shown, until something changes", "[integration][ui][print_panel]")
{
    pick(control<wxChoice>(0), 3);
    auto* preview = control<wxButton>(1);
    CHECK(preview->IsShown());
    CHECK_FALSE(preview->IsEnabled()); // of what?
    panel->SetTargetCount(1);
    press(preview);
    REQUIRE(previewed.size() == 1);
    CHECK(previewed[0] == panel->GetSettings());
    CHECK(said().Contains("Slicing"));

    application::service::SlicedPrint print;
    print.plates.resize(2);
    print.plates[0].estimate = {.layers = 120, .seconds = 7500.0, .grams = 42.0};
    print.plates[1].estimate = {.layers = 90, .seconds = 300.0, .grams = 8.0};
    panel->ShowSliced(&print);
    for (const char* part : {"120", "2 h 10 min", "50 g"})
        CHECK(said().Contains(part));

    panel->ForgetSliced();
    CHECK(said().empty());
    panel->ShowSliced(&print);

    changes = 0;
    type(control<wxSpinCtrlDouble>(0), 0.12);
    CHECK(changes == 1);
    CHECK(said().empty()); // it was about other layers
    tick(control<wxCheckBox>(0), true);
    panel->UsePrinter({BuildVolume{.width = 100, .depth = 100, .height = 100}, std::nullopt});
    CHECK(changes == 3);
    CHECK(panel->GetSettings().volume.width == 100.0);

    press(preview);
    panel->ShowSliced(nullptr, "it is too large");
    CHECK(said().Contains("it is too large"));
    panel->ForgetSliced();
    CHECK(said().Contains("it is too large")); // that stays true
    press(preview);
    panel->ShowSliced(nullptr); // the user stopped it
    CHECK(said().empty());
}

TEST_CASE_METHOD(PrintPanelFixture, "PrintPanel: knows which printers take no G-code from here", "[integration][ui][print_panel]")
{
    using application::service::Printer;
    using application::service::PrinterTechnology;
    panel->SetTargetCount(1);
    const auto told = [&](const wxString& what) {
        return std::ranges::any_of(findDescendants<wxStaticText>(panel), [&](const wxStaticText* text) { return text->IsShown() && text->GetLabelText().Contains(what); });
    };
    panel->UsePrinter({{}, Printer{.id = {}, .manufacturer = "Zed", .name = "Vat", .technology = PrinterTechnology::Resin, .volume = {}, .source = {}}});
    CHECK(control<wxButton>(0)->IsEnabled()); // for its own slicer
    CHECK_FALSE(told("resin"));
    pick(control<wxChoice>(0), 3);
    CHECK(told("resin"));
    CHECK_FALSE(control<wxButton>(0)->IsEnabled());
    CHECK_FALSE(control<wxButton>(1)->IsEnabled());

    panel->UsePrinter({{}, Printer{.id = {}, .manufacturer = "Bambu Lab", .name = "A1", .volume = {}, .source = {}}});
    CHECK(told("Bambu Lab A1"));
    CHECK(control<wxButton>(0)->IsEnabled()); // it may take it
    panel->UsePrinter({{}, Printer{.id = {}, .manufacturer = "Prusa", .name = "MK4S", .volume = {}, .source = {}}});
    CHECK_FALSE(told("may refuse"));
}

TEST_CASE_METHOD(PrintPanelFixture, "PrintPanel: tells where the files are", "[integration][ui][print_panel]")
{
    panel->ShowResult({{"folder/part - plate 1.3mf", "folder/part - plate 2.3mf"}, 5});
    const auto* text = findDescendants<wxStaticText>(panel).back();
    CHECK(text->GetLabel().Contains("part - plate 1.3mf"));
    CHECK(text->GetLabel().Contains("part - plate 2.3mf"));
    CHECK_FALSE(text->GetLabel().Contains("folder"));
}
