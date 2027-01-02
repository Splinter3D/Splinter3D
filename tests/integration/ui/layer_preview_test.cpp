#include "application/service/layer_preview.hpp"
#include "application/service/print_settings.hpp"
#include "geometry/occt/stl_writer.hpp"
#include "geometry/section/mesh.hpp"
#include "platform/settings/settings_registry.hpp"
#include "support/meshes.hpp"
#include "support/temp_dir.hpp"
#include "support/wx_helpers.hpp"
#include "ui/framework/occt/model_viewer_panel.hpp"
#include "ui/layouts/layout_registration.hpp"
#include "ui/menus/menu_registration.hpp"
#include "ui/panels/layer_bar/layer_bar.hpp"
#include "ui/panels/panel_registration.hpp"
#include "ui/panels/print_panel/print_panel.hpp"
#include "ui/toolbars/printer_picker/printer_picker.hpp"
#include "ui/toolbars/toolbar_registration.hpp"
#include "ui/toolbars/transform_toolbar/transform_toolbar.hpp"
#include "ui/widgets/timeline/timeline.hpp"
#include "ui/windows/main_window/main_window.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/menu.h>
#include <wx/spinctrl.h>
#include <wx/statbmp.h>
#include <wx/stattext.h>

using application::service::PrintSettings;
using application::service::Slicer;
using application::service::Vec3;
using Catch::Approx;
using platform::settings::SettingsRegistry;
using tests::support::findDescendant;
using tests::support::findDescendants;
using tests::support::pumpUntil;
using ui::framework::occt::ModelViewerPanel;
using ui::panels::LayerBar;
using ui::panels::PrintPanel;
using ui::toolbars::TransformToolbar;
using ui::widgets::Timeline;

namespace
{
    struct Registered
    {
        Registered()
        {
            ui::menus::RegisterAllMenus();
            ui::toolbars::RegisterAllToolBars();
            ui::layouts::RegisterAllLayouts();
            ui::panels::RegisterAllPanels();
            SettingsRegistry::getInstance().set(ui::framework::occt::kWorkshopSetting, "0");
            SettingsRegistry::getInstance().set(ui::toolbars::kPrinterSetting, "");
            SettingsRegistry::getInstance().set(ui::toolbars::kPrinterVolumeSetting, "");
        }
    };

    class PreviewFixture : Registered
    {
      public:
        PreviewFixture()
        {
            window.showAndWait();
            viewer  = findDescendant<ModelViewerPanel>(window.get());
            bar     = findDescendant<LayerBar>(window.get());
            page    = findDescendant<PrintPanel>(window.get());
            toolbar = findDescendant<TransformToolbar>(window.get());
            REQUIRE(viewer != nullptr);
            REQUIRE(bar != nullptr);
            REQUIRE(page != nullptr);
            auto* slicer = findDescendants<wxChoice>(page).at(0);
            slicer->SetSelection(3); // Splinter3D itself
            send(slicer, wxEVT_CHOICE);
        }

        ~PreviewFixture()
        {
            auto* slicer = findDescendants<wxChoice>(page).at(0);
            slicer->SetSelection(0);
            send(slicer, wxEVT_CHOICE);
        }

        PreviewFixture(const PreviewFixture&)            = delete;
        PreviewFixture& operator=(const PreviewFixture&) = delete;
        PreviewFixture(PreviewFixture&&)                 = delete;
        PreviewFixture& operator=(PreviewFixture&&)      = delete;

        static void send(wxWindow* control, wxEventType type)
        {
            wxCommandEvent event(type, control->GetId());
            event.SetEventObject(control);
            control->ProcessWindowEvent(event);
        }

        void load(const std::string& name, const Vec3& from, const Vec3& to)
        {
            const auto file  = folder.path() / (name + ".stl");
            const auto shape = geometry::section::toShape(tests::support::makeBox(from, to));
            REQUIRE(geometry::occt::writeSTL({{.shape = &shape, .transform = {}}}, file));
            REQUIRE(viewer->loadFile(file));
            REQUIRE(settle());
        }

        bool settle()
        {
            return pumpUntil([this] { return viewer->tasks().idle(); }, std::chrono::seconds(30));
        }

        // Presses "Preview layers" on the page.
        void preview()
        {
            auto* button = findDescendants<wxButton>(page).at(1);
            REQUIRE(button->IsEnabled());
            send(button, wxEVT_BUTTON);
            REQUIRE(settle());
        }

        [[nodiscard]] wxString text() const // of the bar
        {
            return findDescendants<wxStaticText>(bar).at(0)->GetLabelText();
        }

        [[nodiscard]] std::size_t kinds() const
        {
            return static_cast<std::size_t>(std::ranges::count_if(findDescendants<wxStaticBitmap>(bar), [](const wxStaticBitmap* patch) { return patch->IsShown(); }));
        }

        tests::support::ScopedFrame<ui::windows::MainWindow> window;
        tests::support::TempDir                              folder;
        ModelViewerPanel*                                    viewer  = nullptr;
        LayerBar*                                            bar     = nullptr;
        PrintPanel*                                          page    = nullptr;
        TransformToolbar*                                    toolbar = nullptr;
    };
} // namespace

TEST_CASE_METHOD(PreviewFixture, "Layer preview: shows what would be printed, and goes through it", "[integration][ui][layers]")
{
    load("box", {0, 0, 0}, {20, 20, 10});
    CHECK_FALSE(bar->IsShown());
    preview();
    REQUIRE(viewer->GetLayers());
    CHECK(bar->IsShown());
    CHECK(viewer->GetLayers()->layer == 49); // all of it
    CHECK(text().Contains("50 of 50"));
    CHECK(text().Contains("10.00 mm"));
    CHECK(kinds() == 5);                                   // skirt, walls inside and outside, top and bottom, infill
    CHECK_FALSE(findDescendant<wxChoice>(bar)->IsShown()); // there is one plate
    // The bar has room for what the colours are, below the line, however narrow it is.
    for (const int width : {1270, 620})
    {
        CAPTURE(width);
        window->SetSize(width, 720);
        tests::support::pumpTimers();
        // As wide as the window where that has no borders, as on macOS.
        REQUIRE(pumpUntil([&] { return bar->GetSize().x <= width; }));
        wxYield();
        const int below = findDescendant<Timeline>(bar)->GetRect().GetBottom();
        wxRect    last;
        for (const auto* patch : findDescendants<wxStaticBitmap>(bar))
        {
            CHECK(bar->GetClientRect().Contains(patch->GetRect()));
            CHECK(patch->GetRect().y > below);
            CHECK_FALSE(patch->GetRect().Intersects(last));
            last = patch->GetRect();
        }
    }

    viewer->ShowLayer(0, 0);
    CHECK(text().Contains("1 of 50"));
    CHECK(text().Contains("0.20 mm"));
    viewer->ShowLayer(7, 1000); // the nearest there is
    CHECK(viewer->GetLayers()->layer == 49);

    auto*      line = findDescendant<Timeline>(bar);
    wxKeyEvent down(wxEVT_KEY_DOWN);
    down.m_keyCode = WXK_DOWN;
    line->ProcessWindowEvent(down);
    CHECK(viewer->GetLayers()->layer == 48);
    down.m_keyCode = WXK_PAGEUP;
    line->ProcessWindowEvent(down);
    CHECK(viewer->GetLayers()->layer == 38);
    down.m_keyCode = WXK_HOME;
    line->ProcessWindowEvent(down);
    CHECK(viewer->GetLayers()->layer == 0);

    send(findDescendants<wxButton>(bar).at(2), wxEVT_BUTTON); // close
    CHECK_FALSE(viewer->GetLayers());
    CHECK_FALSE(bar->IsShown());
}

TEST_CASE_METHOD(PreviewFixture, "Layer preview: a plate at a time", "[integration][ui][layers]")
{
    load("one", {0, 0, 0}, {180, 180, 1});
    load("two", {300, 0, 0}, {480, 180, 2});
    preview();
    REQUIRE(viewer->GetLayers());
    auto* plates = findDescendant<wxChoice>(bar);
    CHECK(plates->IsShown());
    REQUIRE(plates->GetCount() == 2);
    const auto first = viewer->GetLayers()->onPlate().layers.size();
    plates->SetSelection(1);
    wxCommandEvent event(wxEVT_CHOICE, plates->GetId());
    event.SetEventObject(plates);
    event.SetInt(1);
    plates->ProcessWindowEvent(event);
    CHECK(viewer->GetLayers()->plate == 1);
    CHECK(first + viewer->GetLayers()->onPlate().layers.size() == 15);
    CHECK(viewer->GetLayers()->layer + 1 == viewer->GetLayers()->onPlate().layers.size());
}

TEST_CASE_METHOD(PreviewFixture, "Layer preview: only the objects asked for", "[integration][ui][layers]")
{
    load("low", {0, 0, 0}, {20, 20, 2});
    load("high", {40, 0, 0}, {60, 20, 4});
    preview();
    REQUIRE(viewer->GetLayers());
    CHECK(viewer->GetLayers()->models.empty());
    auto* objects = findDescendants<wxButton>(bar).at(0);
    CHECK(objects->IsShown());
    CHECK(objects->GetLabelText().StartsWith("All objects"));

    // Picks a line of the menu the button opens.
    const auto pick = [&](std::size_t line) {
        std::vector<std::string> lines;
        window->SetPopUp([&](wxMenu& menu) {
            for (const auto* item : menu.GetMenuItems())
                lines.push_back((item->IsCheckable() && item->IsChecked() ? "x " : "") + item->GetItemLabelText().utf8_string());
            wxCommandEvent event(wxEVT_MENU, menu.GetMenuItems()[line]->GetId());
            menu.ProcessEvent(event);
        });
        send(objects, wxEVT_BUTTON);
        window->SetPopUp(nullptr);
        return lines;
    };
    CHECK(pick(2) == std::vector<std::string>{"x All objects", "", "low.stl", "high.stl"});
    CHECK(viewer->GetLayers()->models == application::service::ChosenModels{0});
    CHECK(objects->GetLabelText().StartsWith("low.stl"));
    viewer->ShowLayer(0, 3); // stays so from layer to layer
    CHECK(viewer->GetLayers()->models == application::service::ChosenModels{0});
    CHECK(pick(3) == std::vector<std::string>{"All objects", "", "x low.stl", "high.stl"});
    CHECK(viewer->GetLayers()->models == application::service::ChosenModels{0, 1});
    CHECK(objects->GetLabelText().StartsWith("2 of 2 objects"));
    pick(0);
    CHECK(viewer->GetLayers()->models.empty());
}

TEST_CASE_METHOD(PreviewFixture, "Layer preview: gone as soon as it is not what would be printed", "[integration][ui][layers]")
{
    load("box", {0, 0, 0}, {20, 20, 4});
    load("other", {40, 0, 0}, {60, 20, 4});
    const auto ends = [&](const char* what, const std::function<void()>& change) {
        CAPTURE(what);
        preview();
        REQUIRE(viewer->GetLayers());
        change();
        CHECK_FALSE(viewer->GetLayers());
        CHECK_FALSE(bar->IsShown());
        CHECK(findDescendants<wxStaticText>(page).back()->GetLabelText().empty()); // it was about something else
    };
    ends("moved", [&] { viewer->setTransform(0, {.moveX = 5.0}); });
    ends("undone", [&] { viewer->Undo(); });
    ends("hidden", [&] { viewer->SetModelVisibility(1, false); });
    ends("shown", [&] { viewer->SetModelVisibility(1, true); });
    ends("selected", [&] { viewer->SelectOnly(0); });
    ends("removed", [&] { viewer->RemoveModel(1); });
    ends("a setting", [&] {
        auto* height = findDescendants<wxSpinCtrlDouble>(page).at(0);
        height->SetValue(0.3);
        wxSpinDoubleEvent edited(wxEVT_SPINCTRLDOUBLE, height->GetId(), 0.3);
        edited.SetEventObject(height);
        height->ProcessWindowEvent(edited);
    });
    ends("the printer", [&] {
        auto* printers = findDescendant<wxChoice>(toolbar->GetPrinterPicker());
        printers->SetSelection(1);
        send(printers, wxEVT_CHOICE);
    });
    ends("a tool", [&] { toolbar->OpenTool(TransformToolbar::ActiveTool::Move); });
    ends("another file", [&] { load("third", {80, 0, 0}, {90, 10, 4}); });
}

TEST_CASE_METHOD(PreviewFixture, "Layer preview: says why there is none", "[integration][ui][layers]")
{
    load("tall", {0, 0, 0}, {10, 10, 400});
    preview();
    CHECK_FALSE(viewer->GetLayers());
    CHECK_FALSE(bar->IsShown());
    CHECK(findDescendants<wxStaticText>(page).back()->GetLabelText().Contains("too large"));
}

TEST_CASE_METHOD(PreviewFixture, "Layer preview: given up while it is being made", "[integration][ui][layers]")
{
    load("box", {0, 0, 0}, {60, 60, 30});
    bool          told = false;
    PrintSettings settings;
    settings.slicer = Slicer::Splinter3D;
    viewer->PreviewLayers({0}, settings, [&](const auto&, const auto&) { told = true; });
    viewer->setTransform(0, {.moveX = 5.0});
    viewer->EndLayers();
    REQUIRE(settle());
    CHECK_FALSE(told);
    auto* const button = findDescendants<wxButton>(page).at(1);
    const auto  text   = [this] { return findDescendants<wxStaticText>(page).back()->GetLabelText(); };
    send(button, wxEVT_BUTTON);
    CHECK(text().Contains("Slicing"));
    viewer->SelectOnly(0);
    viewer->ClearSelection();
    viewer->EndLayers();
    CHECK(text().empty()); // it won't be
    REQUIRE(settle());
    CHECK_FALSE(viewer->GetLayers());

    // The last one asked for is the one shown.
    int answers = 0;
    viewer->PreviewLayers({0}, settings, [&](const auto&, const auto&) { ++answers; });
    settings.layer = 0.3;
    viewer->PreviewLayers({0}, settings, [&](const auto&, const auto&) { ++answers; });
    REQUIRE(settle());
    CHECK(answers == 1);
    REQUIRE(viewer->GetLayers());
    CHECK(viewer->GetLayers()->print->settings.layer == Approx(0.3));

    const auto file = folder.path() / "seen.gcode";
    CHECK(viewer->writeLayers(viewer->GetLayers()->print, file));
    REQUIRE(settle());
    CHECK(std::filesystem::file_size(file) > 1000);
    CHECK(viewer->GetLayers()); // saving changes nothing
}
