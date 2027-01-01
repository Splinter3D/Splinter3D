#include "application/service/printer_catalog.hpp"
#include "platform/settings/settings_registry.hpp"
#include "support/wx_helpers.hpp"
#include "ui/toolbars/printer_picker/printer_picker.hpp"
#include "ui/toolbars/transform_toolbar/transform_toolbar.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <vector>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/spinctrl.h>
#include <wx/tglbtn.h>

using application::service::BedShape;
using application::service::BuildVolume;
using application::service::ChosenPrinter;
using application::service::PrinterCatalog;
using Catch::Approx;
using platform::settings::SettingsRegistry;
using tests::support::findDescendant;
using tests::support::findDescendants;
using tests::support::ScopedFrame;
using ui::toolbars::PrinterPicker;
using ui::toolbars::TransformToolbar;

namespace
{
    constexpr const char* kCatalog = R"({"format": 1, "printers": [
        {"id": "acme-cube", "manufacturer": "Acme", "name": "Cube", "technology": "fdm", "bed": "rectangular", "width": 180, "depth": 170, "height": 160.5, "source": "https://example.com"},
        {"id": "acme-delta", "manufacturer": "Acme", "name": "Delta", "technology": "fdm", "bed": "round", "width": 300, "depth": 300, "height": 400, "source": "https://example.com"}]})";

    struct PickerFixture
    {
        ScopedFrame<>              frame{nullptr, wxID_ANY, "PrinterPicker test"};
        PrinterPicker*             picker = nullptr;
        std::vector<ChosenPrinter> told;

        PickerFixture()
        {
            forget();
            build();
        }

        ~PickerFixture()
        {
            forget();
        }

        PickerFixture(const PickerFixture&)            = delete;
        PickerFixture& operator=(const PickerFixture&) = delete;
        PickerFixture(PickerFixture&&)                 = delete;
        PickerFixture& operator=(PickerFixture&&)      = delete;

        static void forget()
        {
            for (const char* key : {ui::toolbars::kPrinterSetting, ui::toolbars::kPrinterVolumeSetting, ui::toolbars::kPrinterRoundBedSetting})
                SettingsRegistry::getInstance().set(key, "");
        }

        void build()
        {
            if (picker != nullptr)
            {
                picker->GetSizePanel()->Destroy();
                picker->Destroy();
            }
            picker = new PrinterPicker(frame.get(), PrinterCatalog::parse(kCatalog));
            picker->SetOnChanged([this](const ChosenPrinter& printer) { told.push_back(printer); });
            frame->Show();
        }

        void pick(int row) const
        {
            auto* list = findDescendant<wxChoice>(picker);
            list->SetSelection(row);
            wxCommandEvent event(wxEVT_CHOICE, list->GetId());
            event.SetEventObject(list);
            event.SetInt(row);
            list->HandleWindowEvent(event);
        }

        void type(std::size_t axis, double value) const
        {
            auto* field = findDescendants<wxSpinCtrlDouble>(picker->GetSizePanel()).at(axis);
            field->SetValue(value);
            wxSpinDoubleEvent event(wxEVT_SPINCTRLDOUBLE, field->GetId(), value);
            event.SetEventObject(field);
            field->HandleWindowEvent(event);
        }

        [[nodiscard]] wxString size() const
        {
            return findDescendant<wxToggleButton>(picker)->GetLabel();
        }
    };
} // namespace

TEST_CASE_METHOD(PickerFixture, "PrinterPicker: starts with a common size", "[integration][ui][printer_picker]")
{
    CHECK(findDescendant<wxChoice>(picker)->GetStringSelection() == "Custom size");
    CHECK(findDescendant<wxChoice>(picker)->GetCount() == 3);
    CHECK(picker->GetChosen().volume == BuildVolume{});
    CHECK_FALSE(picker->GetChosen().known);
    CHECK_FALSE(picker->GetSizePanel()->IsShown());
    CHECK(size() == wxString::FromUTF8("220 \u00D7 220 \u00D7 250 mm"));
}

TEST_CASE_METHOD(PickerFixture, "PrinterPicker: one of the catalog, until its size is changed", "[integration][ui][printer_picker]")
{
    pick(1);
    REQUIRE(told.size() == 1);
    REQUIRE(told[0].known);
    CHECK(told[0].known->id == "acme-cube");
    CHECK(told[0].volume.height == 160.5);
    CHECK(size() == wxString::FromUTF8("180 \u00D7 170 \u00D7 160.5 mm"));
    CHECK_FALSE(picker->GetSizePanel()->IsShown());

    pick(2);
    CHECK(picker->GetChosen().volume.shape == BedShape::Round);
    CHECK(size() == wxString::FromUTF8("\u2300 300 \u00D7 400 mm"));
    CHECK_FALSE(findDescendants<wxSpinCtrlDouble>(picker->GetSizePanel()).at(1)->IsEnabled()); // as deep as it is wide

    type(0, 250.0);
    CHECK(findDescendant<wxChoice>(picker)->GetSelection() == 0);
    const auto own = picker->GetChosen();
    CHECK_FALSE(own.known);
    CHECK(own.volume.shape == BedShape::Round);
    CHECK(own.volume.depth == 250.0);
    CHECK(own.volume.height == 400.0);
    CHECK(told.size() == 3);
}

TEST_CASE_METHOD(PickerFixture, "PrinterPicker: a custom size is asked for", "[integration][ui][printer_picker]")
{
    std::vector<bool> shown;
    picker->SetOnSizeShown([&](bool isShown) { shown.push_back(isShown); });
    pick(1);
    CHECK(shown.empty());
    pick(0);
    CHECK(shown == std::vector<bool>{true});
    CHECK(picker->GetSizePanel()->IsShown());
    CHECK(picker->GetChosen().volume.width == 180.0); // from the last one
    picker->ShowSize(false);
    CHECK_FALSE(findDescendant<wxToggleButton>(picker)->GetValue());
}

TEST_CASE_METHOD(PickerFixture, "PrinterPicker: remembers the printer", "[integration][ui][printer_picker][settings]")
{
    pick(1);
    CHECK(SettingsRegistry::getInstance().get(ui::toolbars::kPrinterSetting) == "acme-cube");
    build();
    REQUIRE(picker->GetChosen().known);
    CHECK(picker->GetChosen().known->id == "acme-cube");

    type(0, 123.45);
    build();
    CHECK_FALSE(picker->GetChosen().known);
    CHECK(picker->GetChosen().volume.width == Approx(123.45));
    CHECK(picker->GetChosen().volume.depth == Approx(170.0));

    // One that left the catalog, and sizes that make no sense.
    SettingsRegistry::getInstance().set(ui::toolbars::kPrinterSetting, "gone");
    SettingsRegistry::getInstance().set(ui::toolbars::kPrinterVolumeSetting, "1 x 99999999");
    build();
    CHECK_FALSE(picker->GetChosen().known);
    CHECK(picker->GetChosen().volume.width == 10.0);
    CHECK(picker->GetChosen().volume.depth == 220.0);
    CHECK(picker->GetChosen().volume.height == 10000.0);
}

TEST_CASE("TransformToolbar: the printer's size and the tools take turns", "[integration][ui][toolbar][printer_picker]")
{
    const ScopedFrame<> frame(nullptr, wxID_ANY, "TransformToolbar test");
    auto*               toolbar = new TransformToolbar(frame.get());
    toolbar->SetEnabled(true);
    toolbar->GetPrinterPicker()->ShowSize(true);
    CHECK(toolbar->GetPrinterPicker()->GetSizePanel()->IsShown());

    toolbar->OpenTool(TransformToolbar::ActiveTool::Move);
    CHECK_FALSE(toolbar->GetPrinterPicker()->GetSizePanel()->IsShown());
    toolbar->GetPrinterPicker()->ShowSize(true);
    CHECK(toolbar->GetActiveTool() == TransformToolbar::ActiveTool::None);
}

TEST_CASE("TransformToolbar: the printer leaves room for the buttons in a narrow window", "[integration][ui][toolbar][printer_picker]")
{
    const ScopedFrame<> frame(nullptr, wxID_ANY, "TransformToolbar test", wxDefaultPosition, wxSize(1270, 300));
    auto*               toolbar = new TransformToolbar(frame.get());
    frame->Show();
    const auto fitsAt = [&](int width) {
        toolbar->SetSize(width, 120);
        return toolbar->GetRedoButton()->GetRect().GetRight() < width;
    };
    CHECK(fitsAt(1270));
    const int usual = toolbar->GetPrinterPicker()->GetSize().x;
    CHECK(fitsAt(900));
    CHECK(toolbar->GetPrinterPicker()->GetSize().x < usual);
    CHECK(fitsAt(1270));
    CHECK(toolbar->GetPrinterPicker()->GetSize().x == usual);
}
