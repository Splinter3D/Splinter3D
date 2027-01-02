#include "application/tasks/task.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/settings/settings_registry.hpp"
#include "support/meshes.hpp"
#include "support/temp_dir.hpp"
#include "support/wx_helpers.hpp"
#include "ui/framework/occt/model_viewer_panel.hpp"
#include "ui/framework/occt/workshop_scene.hpp"
#include "ui/framework/wx/events/shortcut_events/shortcut_events.hpp"
#include "ui/framework/wx/ids/ids.hpp"
#include "ui/layouts/layout_registration.hpp"
#include "ui/menus/menu_registration.hpp"
#include "ui/panels/assembly_bar/assembly_bar.hpp"
#include "ui/panels/edit_panel/edit_panel.hpp"
#include "ui/panels/models_panel/models_panel.hpp"
#include "ui/panels/panel_registration.hpp"
#include "ui/panels/print_panel/print_panel.hpp"
#include "ui/panels/section_panel/force_dialog.hpp"
#include "ui/panels/section_panel/section_panel.hpp"
#include "ui/panels/settings_panel/settings_panel.hpp"
#include "ui/panels/side_dock/side_dock.hpp"
#include "ui/panels/tasks_panel/tasks_panel.hpp"
#include "ui/toolbars/toolbar_registration.hpp"
#include "ui/toolbars/transform_toolbar/transform_toolbar.hpp"
#include "ui/widgets/key_bind_button/key_bind_button.hpp"
#include "ui/windows/main_window/main_window.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <gp_Pnt.hxx>
#include <optional>
#include <thread>
#include <vector>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/combobox.h>
#include <wx/glcanvas.h>
#include <wx/listbox.h>
#include <wx/listctrl.h>
#include <wx/menu.h>
#include <wx/spinctrl.h>
#include <wx/tglbtn.h>

// The whole main window as Bootstrap assembles it: registries -> menus, toolbar,
// layout and viewer -> MainWindow's wiring between toolbar, viewer and EventManager.

namespace ids = ui::framework::wx::ids;
using tests::support::findDescendant;
using tests::support::ScopedFrame;
using tests::support::sendMenuCommand;
using ui::framework::occt::ModelViewerPanel;
using ui::toolbars::TransformToolbar;

namespace
{
    const std::filesystem::path kCube = std::filesystem::path(SPLINTER3D_TEST_ASSETS_DIR) / "stl" / "ascii" / "cube.stl";

    struct RegisteredFactories
    {
        RegisteredFactories()
        {
            ui::menus::RegisterAllMenus();
            ui::toolbars::RegisterAllToolBars();
            ui::layouts::RegisterAllLayouts();
            ui::panels::RegisterAllPanels();
        }
    };

    class MainWindowFixture : RegisteredFactories
    {
      public:
        MainWindowFixture()
        {
            window.showAndWait();
            viewer  = findDescendant<ModelViewerPanel>(window.get());
            toolbar = findDescendant<TransformToolbar>(window.get());
            REQUIRE(viewer != nullptr);
            REQUIRE(toolbar != nullptr);
            // A real dialog would block the test until someone clicks it.
            viewer->SetConfirmConvertLoaded([](ModelViewerPanel::LoadedModelsQuestion, std::size_t) {
                FAIL_CHECK("unexpected \"convert loaded models?\" dialog");
                return false;
            });
            // So would a real menu.
            window->SetPopUp([this](wxMenu& menu) { onMenu(menu); });
        }

        // Waits until every task the viewer started is over.
        bool settle()
        {
            return tests::support::pumpUntil([this] { return viewer->tasks().idle(); });
        }

        // A task that holds the first model until cancelled.
        void hold()
        {
            application::tasks::Task task;
            task.name      = "hold";
            task.operation = "test.hold";
            task.writes    = {viewer->GetModelIds().front()};
            task.work      = [](application::tasks::TaskContext& context) {
                while (!context.cancelled())
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
            };
            task.apply = [] { };
            viewer->tasks().submit(std::move(task));
        }

        std::function<void(wxMenu&)>         onMenu = [](wxMenu&) { }; // before what calls it
        ScopedFrame<ui::windows::MainWindow> window;
        ModelViewerPanel*                    viewer  = nullptr;
        TransformToolbar*                    toolbar = nullptr;
    };
} // namespace

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: File menu exposes the file commands", "[integration][ui][main_window]")
{
    wxMenuBar* menuBar = window->GetMenuBar();
    REQUIRE(menuBar != nullptr);
    REQUIRE(menuBar->FindMenu("File") != wxNOT_FOUND);

    for (int id : {ids::file::kNew, ids::file::kOpen, ids::file::kSave, ids::file::kExit})
    {
        CAPTURE(id);
        CHECK(menuBar->FindItem(id) != nullptr);
    }
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: loading a model enables the transform toolbar", "[integration][ui][main_window]")
{
    auto* moveButton = findDescendant<wxToggleButton>(toolbar);
    auto* combo      = findDescendant<wxComboBox>(toolbar);
    REQUIRE(moveButton != nullptr);
    REQUIRE(combo != nullptr);
    CHECK_FALSE(moveButton->IsEnabled());

    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(settle());

    CHECK(moveButton->IsEnabled());
    REQUIRE(combo->GetCount() == 2);
    CHECK(combo->GetString(1) == "cube.stl");
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: editing a toolbar field moves the selected model", "[integration][ui][main_window]")
{
    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(settle());

    // Select the second model, as the user would in the dropdown.
    auto* combo = findDescendant<wxComboBox>(toolbar);
    combo->SetSelection(2);
    wxCommandEvent pick(wxEVT_COMBOBOX, combo->GetId());
    pick.SetEventObject(combo);
    combo->HandleWindowEvent(pick);
    REQUIRE(toolbar->GetTargetIndex() == 1);

    // Type a value in the X field and commit it.
    wxSpinCtrlDouble* moveX = toolbar->GetMoveX();
    moveX->SetValue(42.0);
    wxSpinDoubleEvent edit(wxEVT_SPINCTRLDOUBLE, moveX->GetId(), 42.0);
    edit.SetEventObject(moveX);
    moveX->HandleWindowEvent(edit);

    CHECK(viewer->GetTransform(1).moveX == 42.0);
    CHECK(viewer->GetTransform(0).moveX == 0.0);
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: switching target refreshes the fields", "[integration][ui][main_window]")
{
    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(settle());
    viewer->setTransform(0, {7, 8, 9, 10, 20, 30});

    auto* combo = findDescendant<wxComboBox>(toolbar);
    combo->SetSelection(1);
    wxCommandEvent pick(wxEVT_COMBOBOX, combo->GetId());
    pick.SetEventObject(combo);
    combo->HandleWindowEvent(pick);

    CHECK(toolbar->GetMoveX()->GetValue() == 7.0);
    CHECK(toolbar->GetMoveZ()->GetValue() == 9.0);
    CHECK(toolbar->GetRotateY()->GetValue() == 20.0);
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: File > New clears the scene and disables the toolbar", "[integration][ui][main_window]")
{
    viewer->loadFile(kCube);
    REQUIRE(settle());
    auto* moveButton = findDescendant<wxToggleButton>(toolbar);
    REQUIRE(moveButton->IsEnabled());

    sendMenuCommand(window.get(), ids::file::kNew);

    CHECK_FALSE(viewer->hasModel());
    CHECK_FALSE(moveButton->IsEnabled());
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: the tasks panel shows while a task runs", "[integration][ui][main_window][tasks]")
{
    auto* panel = findDescendant<ui::panels::TasksPanel>(window.get());
    REQUIRE(panel != nullptr);
    CHECK_FALSE(panel->IsShown());

    REQUIRE(viewer->loadFile(kCube));
    CHECK(panel->IsShown());
    REQUIRE(settle());
    CHECK_FALSE(panel->IsShown());
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: the tasks panel opened by hand stays open", "[integration][ui][main_window][tasks]")
{
    auto* dock  = findDescendant<ui::panels::SideDock>(window.get());
    auto* panel = findDescendant<ui::panels::TasksPanel>(window.get());
    REQUIRE(dock != nullptr);
    REQUIRE(panel != nullptr);

    dock->Open(panel);
    CHECK(panel->IsShown());
    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(settle());
    tests::support::pumpEvents();
    CHECK(panel->IsShown());
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: closing with pending tasks asks first", "[integration][ui][main_window][tasks]")
{
    tests::support::TempDir tmp;
    const auto              output = tmp.path() / "out.stl";
    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(settle());
    hold();
    REQUIRE(viewer->exportFile(output)); // queued behind the holder

    std::size_t asked = 0;
    window->SetConfirmQuit([&](std::size_t pending) {
        asked = pending;
        return false; // Keep working
    });
    window->Close();
    CHECK(asked == 2);
    CHECK(window->IsShown());
    CHECK(viewer->tasks().pending() == 2);

    window->SetConfirmQuit([](std::size_t) { return true; }); // Quit
    window->Close();
    // Not pumped: the frame is only deleted at the next idle, by ScopedFrame.
    CHECK(viewer->tasks().pending() == 0);
    CHECK_FALSE(std::filesystem::exists(output));
    CHECK_FALSE(tests::support::hasTemporaryFiles(tmp.path()));
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: tasks don't open the dock when auto-opening is off", "[integration][ui][main_window][tasks][settings]")
{
    auto* panel = findDescendant<ui::panels::TasksPanel>(window.get());
    REQUIRE(panel != nullptr);
    platform::settings::SettingsRegistry::getInstance().set(ui::windows::kTasksAutoOpenSetting, "0");

    REQUIRE(viewer->loadFile(kCube));
    CHECK_FALSE(panel->IsShown());
    REQUIRE(settle());
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: the dock has a settings page listing every setting", "[integration][ui][main_window][settings]")
{
    auto* dock     = findDescendant<ui::panels::SideDock>(window.get());
    auto* settings = findDescendant<ui::panels::SettingsPanel>(window.get());
    REQUIRE(dock != nullptr);
    REQUIRE(settings != nullptr);
    REQUIRE(dock->GetButton(settings) != nullptr);

    dock->Open(settings);
    tests::support::pumpEvents();
    // Declared by the viewer, the window and the shortcuts (bound after the panels).
    auto& registry = platform::settings::SettingsRegistry::getInstance();
    for (const char* key : {ui::framework::occt::kMeshPrecisionSetting, ui::framework::occt::kComputeBRepSetting,
                            ui::windows::kTasksAutoOpenSetting, "keys.save"})
    {
        CAPTURE(key);
        CHECK(registry.find(key) != nullptr);
    }
    CHECK(findDescendant<ui::widgets::KeyBindButton>(settings) != nullptr);
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: the dock has a models page listing the models", "[integration][ui][main_window]")
{
    auto* dock   = findDescendant<ui::panels::SideDock>(window.get());
    auto* models = findDescendant<ui::panels::ModelsPanel>(window.get());
    REQUIRE(dock != nullptr);
    REQUIRE(models != nullptr);
    REQUIRE(dock->GetButton(models) != nullptr);
    auto* list = findDescendant<wxListCtrl>(models);
    REQUIRE(list != nullptr);
    CHECK(list->GetItemCount() == 0);

    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(settle());
    CHECK(list->GetItemCount() == 1);
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: a page's shortcut opens it, and closes it when open", "[integration][ui][main_window][shortcuts]")
{
    auto* dock = findDescendant<ui::panels::SideDock>(window.get());
    REQUIRE(dock != nullptr);
    const auto press = [this](int keyCode, bool shift) {
        wxKeyEvent event(wxEVT_CHAR_HOOK);
        event.m_keyCode = keyCode;
        event.SetControlDown(true);
        event.SetShiftDown(shift);
        event.SetEventObject(window.get());
        window->ProcessWindowEvent(event);
        tests::support::pumpEvents();
    };
    wxWindow* const models   = findDescendant<ui::panels::ModelsPanel>(window.get());
    wxWindow* const section  = findDescendant<ui::panels::SectionPanel>(window.get());
    wxWindow* const tasks    = findDescendant<ui::panels::TasksPanel>(window.get());
    wxWindow* const settings = findDescendant<ui::panels::SettingsPanel>(window.get());

    press('O', true);
    CHECK(dock->CurrentPage() == models);
    press('P', true);
    CHECK(dock->CurrentPage() == section);
    press('T', true); // another page's key switches to it
    CHECK(dock->CurrentPage() == tasks);
    press(',', false);
    CHECK(dock->CurrentPage() == settings);
    CHECK(settings->IsShown());
    press(',', false);
    CHECK(dock->CurrentPage() == nullptr);
    CHECK_FALSE(settings->IsShown());
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: the File menu shows the current shortcuts", "[integration][ui][main_window][settings]")
{
    wxMenuItem* save = window->GetMenuBar()->FindItem(ids::file::kSave);
    REQUIRE(save != nullptr);
    CHECK(save->GetItemLabel().AfterFirst('\t') == "Ctrl+S");

    platform::settings::SettingsRegistry::getInstance().set("keys.save", "Ctrl+Shift+E");
    CHECK(save->GetItemLabel().AfterFirst('\t') == "Ctrl+Shift+E");
}

namespace
{
    // Two cubes loaded, and the delete dialog replaced by a recorder.
    class SelectionWindowFixture : public MainWindowFixture
    {
      public:
        SelectionWindowFixture()
        {
            REQUIRE(viewer->loadFile(kCube));
            REQUIRE(settle());
            REQUIRE(viewer->loadFile(kCube));
            REQUIRE(settle());
            platform::settings::SettingsRegistry::getInstance().reset(ui::windows::kConfirmDeleteSetting);
            window->SetConfirmDelete([this](const wxString& title, const wxString& message) {
                titles.push_back(title);
                asked.push_back(message);
                return answer;
            });
            combo = findDescendant<wxComboBox>(toolbar);
            REQUIRE(combo != nullptr);
        }

        ~SelectionWindowFixture()
        {
            platform::settings::SettingsRegistry::getInstance().reset(ui::windows::kConfirmDeleteSetting);
        }

        void pick(int entry)
        {
            combo->SetSelection(entry);
            wxCommandEvent event(wxEVT_COMBOBOX, combo->GetId());
            event.SetEventObject(combo);
            combo->HandleWindowEvent(event);
        }

        void openMove()
        {
            auto* button = findDescendant<wxToggleButton>(toolbar);
            button->SetValue(true);
            wxCommandEvent event(wxEVT_TOGGLEBUTTON, button->GetId());
            event.SetEventObject(button);
            event.SetInt(1);
            button->HandleWindowEvent(event);
        }

        wxComboBox*           combo = nullptr;
        std::vector<wxString> asked;
        std::vector<wxString> titles;
        bool                  answer = true;
    };
} // namespace

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: the split page replaces the selected model with parts", "[integration][ui][main_window][section]")
{
    const tests::support::TempDir tmp;
    const auto                    beam = tmp.path() / "beam.stl";
    {
        std::ofstream file(beam);
        const auto    mesh = tests::support::makeBox({0, 0, 0}, {100, 20, 20});
        file << "solid beam\n";
        for (const auto& triangle : mesh.triangles)
        {
            file << "facet normal 0 0 0\nouter loop\n";
            for (const auto& p : mesh.corners(triangle))
                file << "vertex " << p.x << ' ' << p.y << ' ' << p.z << '\n';
            file << "endloop\nendfacet\n";
        }
        file << "endsolid beam\n";
    }
    auto* page = findDescendant<ui::panels::SectionPanel>(window.get());
    REQUIRE(page != nullptr);
    const auto buttonOf = [&](const wxString& label) {
        for (wxWindow* child : tests::support::descendants(page))
            if (auto* button = dynamic_cast<wxButton*>(child); button != nullptr && button->GetLabel() == label)
                return button;
        return static_cast<wxButton*>(nullptr);
    };
    wxButton* split = buttonOf("Split");
    wxButton* guide = buttonOf(wxString::FromUTF8("Assembly guide\u2026"));
    REQUIRE(split != nullptr);
    REQUIRE(guide != nullptr);
    CHECK_FALSE(guide->IsEnabled());
    CHECK_FALSE(split->IsEnabled());

    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(settle());
    REQUIRE(viewer->loadFile(beam));
    REQUIRE(settle());
    CHECK(split->IsEnabled());
    viewer->setTransform(1, {30, 0, 0, 0, 0, 0});
    const auto ids = viewer->GetModelIds();

    page->UsePrinter({.volume = {.width = 60.0, .depth = 60.0, .height = 60.0}, .known = std::nullopt});
    const auto press = [&] {
        wxCommandEvent event(wxEVT_BUTTON, split->GetId());
        event.SetEventObject(split);
        split->ProcessWindowEvent(event);
    };

    viewer->SelectOnly(1);
    press();
    press(); // already being split
    CHECK(viewer->tasks().pending() == 1);
    REQUIRE(settle());
    CHECK(viewer->GetModelNames() == std::vector<wxString>{"cube.stl", "beam part 1", "beam part 2"}); // the cube wasn't selected
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{1, 2});
    // The camera frames the parts where they were put.
    const wxSize canvas = findDescendant<wxGLCanvas>(viewer)->GetClientSize();
    for (const int part : {1, 2})
    {
        const auto    placed = viewer->GetTransform(part);
        const wxPoint shown  = viewer->ProjectToCanvas(gp_Pnt(placed.moveX, placed.moveY, placed.moveZ));
        CHECK(wxRect(canvas).Contains(shown));
    }

    SECTION("in one undo step")
    {
        CHECK(guide->IsEnabled());
        REQUIRE(viewer->Undo());
        CHECK(viewer->GetModelIds() == ids);
        CHECK(viewer->GetTransform(1).moveX == 30.0);
        CHECK_FALSE(guide->IsEnabled()); // nothing is split any more
        REQUIRE(viewer->Redo());
        CHECK(viewer->GetModelNames().size() == 3);
        CHECK(guide->IsEnabled());
    }
    SECTION("whose assembly guide comes back with them, whatever was split meanwhile")
    {
        viewer->RemoveModels({1, 2}); // what deleting them does, once confirmed
        REQUIRE(settle());
        CHECK_FALSE(guide->IsEnabled());
        REQUIRE(viewer->loadFile(beam));
        REQUIRE(settle());
        viewer->SelectOnly(1);
        press();
        REQUIRE(settle());
        REQUIRE(viewer->GetModelNames().size() == 3);
        CHECK(guide->IsEnabled());
        REQUIRE(viewer->Undo()); // the second split
        REQUIRE(viewer->Undo()); // the import
        CHECK_FALSE(guide->IsEnabled());
        REQUIRE(viewer->Undo()); // the removal
        REQUIRE(viewer->GetModelNames().size() == 3);
        CHECK(guide->IsEnabled());
    }
    SECTION("which are shown going back together, with a bar below to play it")
    {
        auto* const bar  = findDescendant<ui::panels::AssemblyBar>(window.get());
        auto* const play = buttonOf("Show assembly");
        REQUIRE(bar != nullptr);
        REQUIRE(play != nullptr);
        CHECK_FALSE(bar->IsShown());
        platform::settings::SettingsRegistry::getInstance().set("viewer.animations", "1");
        wxCommandEvent event(wxEVT_BUTTON, play->GetId());
        event.SetEventObject(play);
        play->ProcessWindowEvent(event);
        REQUIRE(viewer->GetAssembly() != nullptr);
        CHECK(viewer->GetAssembly()->isPlaying());
        CHECK(viewer->GetAssembly()->motions().front().assembly().name == "beam");
        CHECK(bar->IsShown());
        CHECK(bar->GetSize().x > window->GetClientSize().x / 2);
        REQUIRE(viewer->Undo());
        CHECK_FALSE(bar->IsShown());
        CHECK_FALSE(play->IsEnabled());
    }
    SECTION("which are shown put together, until something changes")
    {
        wxToggleButton* whole = nullptr;
        for (auto* const button : tests::support::findDescendants<wxToggleButton>(window.get()))
            if (button->GetLabel() == "Assembled view")
                whole = button;
        REQUIRE(whole != nullptr);
        REQUIRE(whole->IsEnabled());
        whole->SetValue(true);
        wxCommandEvent event(wxEVT_TOGGLEBUTTON, whole->GetId());
        event.SetEventObject(whole);
        event.SetInt(1);
        whole->ProcessWindowEvent(event);
        CHECK(viewer->IsAssembledShown());
        CHECK(whole->GetValue());
        REQUIRE(viewer->Undo());
        CHECK_FALSE(viewer->IsAssembledShown());
        CHECK_FALSE(whole->GetValue());
        CHECK_FALSE(whole->IsEnabled());
    }
    SECTION("whose assembly guide goes with the scene")
    {
        viewer->newFile();
        REQUIRE(settle());
        CHECK_FALSE(guide->IsEnabled());
        REQUIRE(viewer->Undo());
        CHECK(guide->IsEnabled());
    }
    SECTION("which can be exported, each to its file")
    {
        const auto  folder = tmp.path() / "parts";
        std::size_t asked  = 0;
        bool        answer = false;
        viewer->SetConfirmOverwrite([&](std::size_t files) {
            asked = files;
            return answer;
        });
        REQUIRE(viewer->exportParts(viewer->GetSelectedIndices(), folder));
        REQUIRE(settle());
        CHECK(asked == 0);
        CHECK(std::filesystem::exists(folder / "beam part 1.stl"));
        CHECK(std::filesystem::exists(folder / "beam part 2.stl"));
        CHECK_FALSE(std::filesystem::exists(folder / "cube.stl"));

        std::filesystem::remove(folder / "beam part 1.stl");
        CHECK_FALSE(viewer->exportParts({1, 2}, folder)); // declined
        CHECK(asked == 1);
        CHECK_FALSE(std::filesystem::exists(folder / "beam part 1.stl"));
        answer = true;
        CHECK(viewer->exportParts({1, 2}, folder));
        REQUIRE(settle());
        CHECK(std::filesystem::exists(folder / "beam part 1.stl"));
    }
    SECTION("acting on every shown model when none is selected")
    {
        viewer->ClearSelection();
        window->HideModels({0, 1, 2});
        CHECK_FALSE(split->IsEnabled());
        window->ShowAllModels();
        CHECK(split->IsEnabled());
        press();
        REQUIRE(settle());
        CHECK(viewer->GetModelNames().size() == 3); // all fit
        CHECK(viewer->GetSelectedIndices().size() == 3);
    }
    SECTION("laying the plates of several models side by side")
    {
        REQUIRE(viewer->Undo());
        viewer->setTransform(1, {}); // on the cube
        viewer->ClearSelection();
        press();
        REQUIRE(settle());
        REQUIRE(viewer->GetModelNames().size() == 3);
        for (const int part : {1, 2}) // the cube is 1 mm wide
            CHECK(std::abs(viewer->GetTransform(part).moveX - viewer->GetTransform(0).moveX) > 20.0);
    }
    SECTION("keeping the camera when the parts stay assembled")
    {
        REQUIRE(viewer->Undo());
        std::vector<wxCheckBox*> boxes;
        for (wxWindow* child : tests::support::descendants(page))
            if (auto* box = dynamic_cast<wxCheckBox*>(child))
                boxes.push_back(box);
        REQUIRE(boxes.size() == 5); // orient, assembled, then weight, strain and the cutting plane
        boxes[1]->SetValue(true);
        viewer->FocusModel(1);
        const auto eye = viewer->CameraEye();
        viewer->SelectOnly(1);
        press();
        REQUIRE(settle());
        REQUIRE(viewer->GetModelNames().size() == 3);
        CHECK(viewer->CameraEye() == eye);
    }
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: models are cut along the plane the split page shows", "[integration][ui][main_window][section][cut]")
{
    auto* page = findDescendant<ui::panels::SectionPanel>(window.get());
    auto* dock = findDescendant<ui::panels::SideDock>(window.get());
    REQUIRE(page != nullptr);
    REQUIRE(dock != nullptr);
    std::vector<wxSpinCtrlDouble*> fields;
    wxCheckBox*                    show   = nullptr;
    wxButton*                      cut    = nullptr;
    wxChoice*                      joint  = nullptr;
    wxChoice*                      across = nullptr;
    for (wxWindow* child : tests::support::descendants(page))
    {
        if (auto* field = dynamic_cast<wxSpinCtrlDouble*>(child))
            fields.push_back(field);
        if (auto* box = dynamic_cast<wxCheckBox*>(child); box != nullptr && box->GetLabel() == "Show the cutting plane")
            show = box;
        if (auto* button = dynamic_cast<wxButton*>(child); button != nullptr && button->GetLabel() == "Cut")
            cut = button;
        if (auto* choice = dynamic_cast<wxChoice*>(child))
        {
            if (choice->FindString("None (flat cuts, to glue)") != wxNOT_FOUND)
                joint = choice;
            if (choice->FindString("Y (front to back)") != wxNOT_FOUND)
                across = choice;
        }
    }
    REQUIRE(show != nullptr);
    REQUIRE(cut != nullptr);
    REQUIRE(joint != nullptr);
    REQUIRE(across != nullptr);
    REQUIRE(fields.size() == 5); // clearance and force, then those of the cutting plane
    wxSpinCtrlDouble* const position = fields[2];
    joint->SetSelection(joint->FindString("None (flat cuts, to glue)")); // the cubes are 1 mm wide
    const auto tick = [&](bool on) {
        show->SetValue(on);
        wxCommandEvent event(wxEVT_CHECKBOX, show->GetId());
        event.SetEventObject(show);
        show->ProcessWindowEvent(event);
    };
    const auto press = [&] {
        wxCommandEvent event(wxEVT_BUTTON, cut->GetId());
        event.SetEventObject(cut);
        cut->ProcessWindowEvent(event);
    };

    dock->Open(page);
    viewer->setTransform(1, {3, 0, 0, 0, 0, 0});
    REQUIRE(settle());
    viewer->SelectOnly(1);
    CHECK_FALSE(viewer->IsCutPlaneShown());
    viewer->FitAll();
    const wxPoint before = viewer->ProjectToCanvas(gp_Pnt(3, 0, 0));
    tick(true);
    CHECK(viewer->IsCutPlaneShown());
    viewer->FitAll(); // it frames the models, not the plane
    CHECK(viewer->ProjectToCanvas(gp_Pnt(3, 0, 0)) == before);

    across->SetSelection(0);
    wxCommandEvent chosen(wxEVT_CHOICE, across->GetId());
    chosen.SetEventObject(across);
    across->ProcessWindowEvent(chosen);
    CHECK(position->GetValue() == 3.5);

    // It follows the model, and the mouse.
    viewer->setTransform(1, {5, 0, 0, 0, 0, 0});
    viewer->SelectOnly(0);
    CHECK(position->GetValue() == 0.5);
    viewer->SelectOnly(1);
    CHECK(position->GetValue() == 5.5);
    viewer->FitAll();
    const wxPoint from = viewer->ProjectToCanvas(gp_Pnt(5.5, 0.5, 0.5));
    const wxPoint to   = viewer->ProjectToCanvas(gp_Pnt(5.75, 0.5, 0.5));
    REQUIRE(viewer->SimulateCutDrag(from, to));
    CHECK(position->GetValue() == Catch::Approx(5.75).margin(0.03));

    // Of two models, only the one it goes through is cut.
    viewer->ToggleSelected(0);
    press();
    CHECK_FALSE(viewer->IsCutPlaneShown());
    REQUIRE(settle());
    CHECK(viewer->GetModelNames() == std::vector<wxString>{"cube.stl", "cube part 1", "cube part 2"});
    CHECK(viewer->GetBounds({1})->min.x == Catch::Approx(5.0));
    CHECK(viewer->GetBounds({1})->max.x == Catch::Approx(position->GetValue()).margin(0.05));
    CHECK(viewer->GetBounds({2})->max.x == Catch::Approx(6.0));
    REQUIRE(viewer->Undo());
    CHECK(viewer->GetModelNames().size() == 2);

    // It is no longer in the way of anything once the page is closed.
    tick(true);
    CHECK(viewer->IsCutPlaneShown());
    dock->Close();
    CHECK_FALSE(viewer->IsCutPlaneShown());
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: Command/Ctrl+J makes one model of the selected ones", "[integration][ui][main_window][unite]")
{
    const auto pressJ = [this] {
        wxKeyEvent key(wxEVT_CHAR_HOOK);
        key.m_keyCode = 'J';
        key.SetControlDown(true);
        key.SetEventObject(window.get());
        window->ProcessWindowEvent(key);
    };
    const auto status = [this] { return window->GetStatusBar()->GetStatusText(); };
    const auto ready  = status();
    REQUIRE(platform::settings::SettingsRegistry::getInstance().get("keys.unite") == "Ctrl+J");
    const auto ids = viewer->GetModelIds();

    viewer->SelectOnly(0);
    pressJ(); // it takes two
    CHECK(viewer->tasks().pending() == 0);
    CHECK(status() == ready);

    viewer->setTransform(1, {1, 0, 0, 0, 0, 0}); // face to face
    viewer->Select({0, 1});
    pressJ();
    CHECK(status().StartsWith("Uniting 2 models"));
    pressJ(); // already being united
    CHECK(viewer->tasks().pending() == 1);
    CHECK(status().StartsWith("Uniting 2 models"));
    REQUIRE(settle());
    CHECK(viewer->GetModelNames() == std::vector<wxString>{"cube union"});
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{0});
    CHECK(status() == "cube union: 2 models are now one.");
    CHECK(viewer->GetBounds({0})->size().x == Catch::Approx(2.0));

    REQUIRE(viewer->Undo());
    CHECK(viewer->GetModelIds() == ids);
    CHECK(viewer->GetTransform(1).moveX == 1.0);
    CHECK(status() == ready);
    REQUIRE(viewer->Redo());
    CHECK(viewer->GetModelNames().size() == 1);
    REQUIRE(viewer->Undo());

    // Apart, they are one model all the same, and it says so.
    viewer->setTransform(1, {4, 0, 0, 0, 0, 0});
    viewer->Select({0, 1});
    CHECK(window->UniteModels({0, 1}));
    REQUIRE(settle());
    CHECK(status() == "cube union: 2 models are now one, in 2 pieces that don't touch.");
    CHECK_FALSE(window->UniteModels({0}));
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: the selection drives the target dropdown", "[integration][ui][main_window][selection]")
{
    viewer->SelectOnly(1);
    CHECK(toolbar->GetTargetIndex() == 1);
    viewer->ToggleSelected(0);
    CHECK(toolbar->GetTargetIndex() == ModelViewerPanel::kSelectionTarget);
    CHECK(combo->GetCount() == 4); // All models, 2 cubes, "2 selected"
    viewer->ClearSelection();
    CHECK(toolbar->GetTargetIndex() == -1);
    CHECK(combo->GetCount() == 3);
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: the models list and the viewer share the selection", "[integration][ui][main_window][selection]")
{
    auto* list = findDescendant<wxListCtrl>(findDescendant<ui::panels::ModelsPanel>(window.get()));
    REQUIRE(list != nullptr);
    REQUIRE(list->GetItemCount() == 2);
    const auto clickRow = [list](int row, bool command) {
        wxRect rect;
        REQUIRE(list->GetItemRect(row, rect));
        wxMouseEvent event(wxEVT_LEFT_DOWN);
        event.m_x = rect.x + 4;
        event.m_y = rect.y + rect.height / 2;
        event.SetControlDown(command);
        event.SetEventObject(list);
        list->ProcessWindowEvent(event);
    };

    clickRow(1, false);
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{1});
    clickRow(0, true);
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{1, 0});
    CHECK(list->GetItemState(0, wxLIST_STATE_SELECTED) != 0);
    CHECK(list->GetItemState(1, wxLIST_STATE_SELECTED) != 0);

    viewer->SelectOnly(0); // from the viewport
    CHECK(list->GetItemState(0, wxLIST_STATE_SELECTED) != 0);
    CHECK(list->GetItemState(1, wxLIST_STATE_SELECTED) == 0);
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: the target dropdown drives the selection", "[integration][ui][main_window][selection]")
{
    pick(1);
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{0});
    pick(0);
    CHECK(viewer->GetSelectedIndices().empty());
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: a click on empty space closes the open panel", "[integration][ui][main_window][selection]")
{
    viewer->SelectOnly(0);
    openMove();
    REQUIRE(toolbar->GetActiveTool() == TransformToolbar::ActiveTool::Move);

    viewer->SimulateClick(wxPoint(2, 2), false);
    CHECK(toolbar->GetActiveTool() == TransformToolbar::ActiveTool::None);
    CHECK(viewer->GetSelectedIndices().empty());
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: Move opens on the selected model", "[integration][ui][main_window][selection]")
{
    viewer->setTransform(1, {7, 0, 0, 0, 0, 0});
    REQUIRE(settle());
    viewer->SelectOnly(1);
    openMove();
    CHECK(toolbar->GetTargetIndex() == 1);
    CHECK(toolbar->GetMoveX()->GetValue() == 7.0);

    viewer->ToggleSelected(0); // a group: fields start from zero
    CHECK(toolbar->GetMoveX()->GetValue() == 0.0);
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: models are saved for printing", "[integration][ui][main_window][print]")
{
    const tests::support::TempDir folder;
    auto*                         page = tests::support::findDescendant<ui::panels::PrintPanel>(window.get());
    REQUIRE(page != nullptr);

    application::tasks::PrintReport report;
    std::size_t                     replaced = 0;
    viewer->SetConfirmOverwrite([&](std::size_t files) {
        replaced = files;
        return false;
    });
    const auto save = [&](const application::service::PrintSettings& settings) {
        const bool isSaved = viewer->exportPrint({0, 1}, settings, folder.path() / "cubes.3mf", [&](const application::tasks::PrintReport& done) { report = done; });
        REQUIRE(settle());
        return isSaved;
    };
    REQUIRE(save(page->GetSettings()));
    CHECK(report.models == 2);
    CHECK(report.files == std::vector<std::filesystem::path>{folder.path() / "cubes.3mf"});
    CHECK(std::filesystem::file_size(report.files[0]) > 500);
    REQUIRE(save(page->GetSettings())); // the file the user named is theirs to replace
    CHECK(replaced == 0);

    // A plate each: those are only replaced once the user says so.
    auto tiny   = page->GetSettings();
    tiny.volume = {.width = 1.5, .depth = 1.5, .height = 2};
    REQUIRE(save(tiny));
    CHECK(report.files.size() == 2);
    CHECK_FALSE(save(tiny));
    CHECK(replaced == 2);

    // Exporting to a file of that kind does the same, as the page is set.
    CHECK(viewer->exportFile(folder.path() / "all.3MF"));
    REQUIRE(settle());
    std::ifstream in(folder.path() / "all.3MF", std::ios::binary);
    std::string   start(2, ' ');
    in.read(start.data(), 2);
    CHECK(start == "PK");
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: the Paint tool paints, and clears", "[integration][ui][main_window][paint]")
{
    using application::service::PaintReach;
    auto* paint = toolbar->GetPaint();
    REQUIRE(tests::support::pumpUntil([this] { return viewer->PickDataReady(); }));
    const auto point = viewer->ProjectToCanvas(gp_Pnt(0.5, 0.5, 1.0));
    const auto click = [&] {
        viewer->SimulateClick(point, false);
        REQUIRE(settle());
    };

    toolbar->OpenTool(TransformToolbar::ActiveTool::Paint);
    paint->PickReach(PaintReach::Model);
    paint->PickColour(application::service::Rgb{1, 2, 3});
    CHECK(paint->GetColours().back() == application::service::Rgb{1, 2, 3});
    click();
    REQUIRE(viewer->GetPaint(0) != nullptr);
    CHECK(viewer->GetPaint(0)->at(0) == application::service::Rgb{1, 2, 3});

    // The eraser, and the button that takes it all off.
    paint->PickColour(std::nullopt);
    click();
    CHECK(viewer->GetPaint(0) == nullptr);
    REQUIRE(viewer->Undo());
    CHECK(viewer->GetPaint(0) != nullptr);
    wxCommandEvent clear(wxEVT_BUTTON, paint->GetClear()->GetId());
    clear.SetEventObject(paint->GetClear());
    paint->GetClear()->HandleWindowEvent(clear);
    REQUIRE(settle());
    CHECK(viewer->GetPaint(0) == nullptr);

    // Another tool: a click selects.
    toolbar->OpenTool(TransformToolbar::ActiveTool::Move);
    click();
    CHECK(viewer->GetPaint(0) == nullptr);
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{0});
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: a model is given the size typed, in the unit picked", "[integration][ui][main_window][scale]")
{
    auto& settings = platform::settings::SettingsRegistry::getInstance();
    auto* scale    = toolbar->GetScale();
    viewer->SelectOnly(1);
    toolbar->OpenTool(TransformToolbar::ActiveTool::Scale);
    CHECK(scale->GetSize(0)->GetValue() == Catch::Approx(1.0));
    CHECK(scale->GetPercent()->GetValue() == Catch::Approx(100.0));

    const auto type = [this](wxSpinCtrlDouble* field, double value) {
        field->SetValue(value);
        wxSpinDoubleEvent edit(wxEVT_SPINCTRLDOUBLE, field->GetId(), value);
        edit.SetEventObject(field);
        field->HandleWindowEvent(edit);
        REQUIRE(settle());
    };
    const auto sizeOf = [this](int model, std::size_t axis) { return viewer->GetSize(model)->millimeters.at(axis); };

    // 5 cm high: the rest follows.
    scale->GetUnits()->SetStringSelection("cm");
    wxCommandEvent picked(wxEVT_CHOICE, scale->GetUnits()->GetId());
    picked.SetEventObject(scale->GetUnits());
    scale->GetUnits()->HandleWindowEvent(picked);
    CHECK(settings.get(ui::toolbars::kScaleUnitSetting) == "cm");
    CHECK(scale->GetSize(2)->GetValue() == Catch::Approx(0.1));
    type(scale->GetSize(2), 5.0);
    CHECK(sizeOf(1, 2) == Catch::Approx(50.0));
    CHECK(sizeOf(1, 0) == Catch::Approx(50.0));
    CHECK(sizeOf(0, 0) == Catch::Approx(1.0));
    CHECK(scale->GetSize(0)->GetValue() == Catch::Approx(5.0));
    CHECK(scale->GetPercent()->GetValue() == Catch::Approx(5000.0));

    // One side alone, then back to the size it came in.
    scale->GetKeep()->SetValue(false);
    type(scale->GetSize(0), 2.0);
    CHECK(sizeOf(1, 0) == Catch::Approx(20.0));
    CHECK(sizeOf(1, 2) == Catch::Approx(50.0));
    REQUIRE(viewer->Undo());
    CHECK(scale->GetSize(0)->GetValue() == Catch::Approx(5.0));
    type(scale->GetPercent(), 100.0);
    CHECK(sizeOf(1, 2) == Catch::Approx(1.0));

    settings.reset(ui::toolbars::kScaleUnitSetting);
    settings.reset(ui::toolbars::kScaleKeepSetting);
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: deleting asks first", "[integration][ui][main_window][selection]")
{
    viewer->SelectOnly(0);
    answer = false;
    window->DeleteModels(viewer->GetSelectedIndices());
    REQUIRE(settle());
    CHECK(viewer->GetModelNames().size() == 2);
    CHECK(asked == std::vector<wxString>{"Delete \"cube.stl\"?"});
    CHECK(titles == std::vector<wxString>{"Delete model"});
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{0}); // nothing changed

    answer = true;
    window->DeleteModels(viewer->GetSelectedIndices());
    REQUIRE(settle());
    CHECK(viewer->GetModelNames() == std::vector<wxString>{"cube.stl (2)"});
    CHECK(viewer->GetSelectedIndices().empty());
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: deleting without confirmation", "[integration][ui][main_window][selection]")
{
    platform::settings::SettingsRegistry::getInstance().set(ui::windows::kConfirmDeleteSetting, "0");
    window->DeleteModels({1});
    REQUIRE(settle());
    CHECK(asked.empty());
    CHECK(viewer->GetModelNames() == std::vector<wxString>{"cube.stl"});
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: deleting several models", "[integration][ui][main_window][selection]")
{
    viewer->SelectOnly(0);
    viewer->ToggleSelected(1);
    window->DeleteModels(viewer->GetSelectedIndices());
    REQUIRE(settle());
    CHECK(asked == std::vector<wxString>{"Delete 2 models?"});
    CHECK(titles == std::vector<wxString>{"Delete models"});
    CHECK_FALSE(viewer->hasModel());
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: nothing selected, nothing deleted", "[integration][ui][main_window][selection]")
{
    window->DeleteModels({});
    CHECK(asked.empty());
    CHECK(viewer->GetModelNames().size() == 2);
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: the delete key deletes the selection", "[integration][ui][main_window][selection]")
{
    viewer->SelectOnly(1);
    wxKeyEvent key(wxEVT_CHAR_HOOK);
#if defined(__WXOSX__)
    key.m_keyCode = WXK_BACK;
#else
    key.m_keyCode = WXK_DELETE;
#endif
    key.SetEventObject(window.get());
    window->ProcessWindowEvent(key);
    REQUIRE(settle());
    CHECK(asked.size() == 1);
    CHECK(viewer->GetModelNames() == std::vector<wxString>{"cube.stl"});
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: H hides the selected models", "[integration][ui][main_window][selection]")
{
    const auto pressH = [this] {
        wxKeyEvent key(wxEVT_CHAR_HOOK);
        key.m_keyCode = 'H';
        key.SetEventObject(window.get());
        window->ProcessWindowEvent(key);
    };
    REQUIRE(platform::settings::SettingsRegistry::getInstance().get("keys.hide_selection") == "H");
    pressH(); // nothing selected: nothing hidden
    CHECK(viewer->GetModelVisibility() == std::vector<bool>{true, true});

    viewer->SelectOnly(1);
    pressH();
    CHECK(viewer->GetModelVisibility() == std::vector<bool>{true, false});
    CHECK(viewer->GetSelectedIndices().empty());
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: the models page's buttons act on the selection", "[integration][ui][main_window][selection]")
{
    auto* models = findDescendant<ui::panels::ModelsPanel>(window.get());
    REQUIRE(models != nullptr);
    const auto press = [models](const wxString& label) {
        for (wxWindow* child : models->GetChildren())
            if (auto* button = dynamic_cast<wxButton*>(child); button != nullptr && button->GetLabel() == label)
            {
                REQUIRE(button->IsEnabled());
                wxCommandEvent event(wxEVT_BUTTON, button->GetId());
                event.SetEventObject(button);
                button->ProcessWindowEvent(event);
                return;
            }
        FAIL("no enabled button " << label.utf8_string());
    };

    viewer->SelectOnly(1);
    press("Show only");
    CHECK(viewer->GetModelVisibility() == std::vector<bool>{false, true});
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{1}); // still selected

    press("Hide");
    CHECK(viewer->GetModelVisibility() == std::vector<bool>{false, false});

    viewer->SetModelVisibility(0, true);
    viewer->SelectOnly(0);
    press("Delete");
    REQUIRE(settle());
    CHECK(titles == std::vector<wxString>{"Delete model"});
    CHECK(viewer->GetModelNames() == std::vector<wxString>{"cube.stl (2)"});
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: a removal during the delete dialog doesn't change what is deleted", "[integration][ui][main_window][selection]")
{
    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(settle());
    window->SetConfirmDelete([this](const wxString&, const wxString&) {
        viewer->RemoveModel(0); // an earlier removal lands while the dialog is up
        return true;
    });
    window->DeleteModels({1}); // "cube.stl (2)"
    REQUIRE(settle());
    CHECK(viewer->GetModelNames() == std::vector<wxString>{"cube.stl (3)"});
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: picking a hidden model in the dropdown selects it", "[integration][ui][main_window][selection]")
{
    viewer->SetModelVisibility(1, false);
    viewer->SelectOnly(0);
    pick(2); // the hidden model
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{1});
    CHECK(toolbar->GetTargetIndex() == 1);
    CHECK(viewer->GetModelVisibility() == std::vector<bool>{true, false});
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: Command/Ctrl+D duplicates the selection, asking how many times", "[integration][ui][main_window][selection]")
{
    std::vector<std::size_t> askedFor; // how many models each question was about
    std::optional<int>       copies = 2;
    window->SetAskCopies([&](std::size_t models) {
        askedFor.push_back(models);
        return copies;
    });
    const auto pressD = [this] {
        wxKeyEvent key(wxEVT_CHAR_HOOK);
        key.m_keyCode = 'D';
        key.SetControlDown(true);
        key.SetEventObject(window.get());
        window->ProcessWindowEvent(key);
    };
    REQUIRE(platform::settings::SettingsRegistry::getInstance().get("keys.duplicate") == "Ctrl+D");

    pressD(); // nothing selected: not asked
    CHECK(askedFor.empty());

    viewer->SelectOnly(0);
    viewer->ToggleSelected(1);
    copies = std::nullopt; // cancelled
    pressD();
    CHECK(askedFor == std::vector<std::size_t>{2});
    CHECK(viewer->GetModelNames().size() == 2);

    copies = 2;
    pressD();
    CHECK(viewer->GetModelNames().size() == 6);
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{2, 3, 4, 5}); // the copies
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: Show all shows every model", "[integration][ui][main_window]")
{
    auto* models = findDescendant<ui::panels::ModelsPanel>(window.get());
    REQUIRE(models != nullptr);
    wxButton* showAll = nullptr;
    for (wxWindow* child : models->GetChildren())
        if (auto* button = dynamic_cast<wxButton*>(child); button != nullptr && button->GetLabel() == "Show all")
            showAll = button;
    REQUIRE(showAll != nullptr);

    viewer->SetModelVisibility(0, false);
    viewer->SetModelVisibility(1, false);
    wxCommandEvent event(wxEVT_BUTTON, showAll->GetId());
    event.SetEventObject(showAll);
    showAll->ProcessWindowEvent(event);
    CHECK(viewer->GetModelVisibility() == std::vector<bool>{true, true});
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: the Duplicate button copies the selection", "[integration][ui][main_window][selection]")
{
    window->SetAskCopies([](std::size_t) { return std::optional<int>{1}; });
    auto* models = findDescendant<ui::panels::ModelsPanel>(window.get());
    REQUIRE(models != nullptr);
    wxButton* duplicate = nullptr;
    for (wxWindow* child : models->GetChildren())
        if (auto* button = dynamic_cast<wxButton*>(child); button != nullptr && button->GetLabel() == "Duplicate")
            duplicate = button;
    REQUIRE(duplicate != nullptr);

    viewer->SelectOnly(1);
    wxCommandEvent event(wxEVT_BUTTON, duplicate->GetId());
    event.SetEventObject(duplicate);
    duplicate->ProcessWindowEvent(event);
    CHECK(viewer->GetModelNames() == std::vector<wxString>{"cube.stl", "cube.stl (2)", "cube.stl (3)"});
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{2});
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: after clicking a model, the delete key deletes it even from a field", "[integration][ui][main_window][selection]")
{
    viewer->setTransform(1, {3, 0, 0, 0, 0, 0});
    REQUIRE(settle());
    REQUIRE(tests::support::pumpUntil([this] { return viewer->PickDataReady(); }));
    viewer->FitAll();
    openMove();
    if (!tests::support::focusAndWait(toolbar->GetMoveX()))
        SKIP("the window manager never activated the test window");
    REQUIRE(ui::framework::wx::events::isTypingField(wxWindow::FindFocus()));

    auto*         canvas = findDescendant<wxGLCanvas>(viewer);
    const wxPoint c1     = viewer->ProjectToCanvas(gp_Pnt(3.5, 0.5, 0.5));
    for (const wxEventType type : {wxEVT_LEFT_DOWN, wxEVT_LEFT_UP})
    {
        wxMouseEvent click(type);
        click.SetEventObject(canvas);
        click.SetPosition(c1);
        click.m_x = c1.x;
        click.m_y = c1.y;
        canvas->HandleWindowEvent(click);
    }
    tests::support::pumpEvents();
    REQUIRE(viewer->GetSelectedIndices() == std::vector<int>{1});

    wxKeyEvent key(wxEVT_CHAR_HOOK);
#if defined(__WXOSX__)
    key.m_keyCode = WXK_BACK;
#else
    key.m_keyCode = WXK_DELETE;
#endif
    key.SetEventObject(window.get());
    window->ProcessWindowEvent(key);
    REQUIRE(settle());
    CHECK(asked.size() == 1);
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: the delete key works with the target dropdown focused", "[integration][ui][main_window][selection]")
{
    viewer->SelectOnly(1);
    openMove();
    combo->SetFocus();
    tests::support::pumpEvents();

    wxKeyEvent key(wxEVT_CHAR_HOOK);
#if defined(__WXOSX__)
    key.m_keyCode = WXK_BACK;
#else
    key.m_keyCode = WXK_DELETE;
#endif
    key.SetEventObject(window.get());
    window->ProcessWindowEvent(key);
    REQUIRE(settle());
    CHECK(asked.size() == 1);
}

namespace
{
    // Returns whether the window let the key go on (nothing handled it).
    bool pressEscape(wxWindow* window)
    {
        wxKeyEvent key(wxEVT_CHAR_HOOK);
        key.m_keyCode = WXK_ESCAPE;
        key.SetEventObject(window);
        window->ProcessWindowEvent(key);
        return key.GetSkipped();
    }
} // namespace

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: Escape closes the tool and clears the selection", "[integration][ui][main_window][selection]")
{
    viewer->SelectOnly(0);
    viewer->ToggleSelected(1);
    openMove();
    REQUIRE(toolbar->GetActiveTool() == TransformToolbar::ActiveTool::Move);

    CHECK_FALSE(pressEscape(window.get()));
    CHECK(toolbar->GetActiveTool() == TransformToolbar::ActiveTool::None);
    CHECK(viewer->GetSelectedIndices().empty());
    CHECK(toolbar->GetTargetIndex() == -1);

    CHECK(pressEscape(window.get())); // nothing left to clear: the key goes on
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: a double click in the list of forces edits one on its model", "[integration][ui][main_window][loads]")
{
    using application::service::ForceDirection;
    auto* page = findDescendant<ui::panels::SectionPanel>(window.get());
    findDescendant<ui::panels::SideDock>(window.get())->Open(page);
    viewer->setTransform(1, {4, 0, 0, 0, 0, 0}); // out of the way
    REQUIRE(tests::support::pumpUntil([this] { return viewer->PickDataReady(); }));
    viewer->FitAll();
    const auto    at  = viewer->GetTransform(0);
    const wxPoint top = viewer->ProjectToCanvas(gp_Pnt(at.moveX + 0.5, at.moveY + 0.5, at.moveZ + 1.0));
    viewer->SetLoadTool(application::service::LoadTool::Force, ForceDirection::Down, 25.0);
    viewer->SimulateClick(top, false);
    viewer->SetLoadTool(application::service::LoadTool::None, ForceDirection::Down, 25.0);
    REQUIRE(viewer->GetLoads().size() == 1);

    auto*      list        = findDescendant<wxListBox>(page);
    const auto doubleClick = [&] {
        list->SetSelection(0);
        wxCommandEvent event(wxEVT_LISTBOX_DCLICK, list->GetId());
        event.SetEventObject(list);
        list->ProcessWindowEvent(event);
    };
    page->SetAskForce([](const ui::panels::SectionPanel::LoadRow& row) {
        CHECK(row.way == ForceDirection::Down);
        return ui::panels::ForceEdit{.way = ForceDirection::Left, .newtons = 180.0, .isMoved = true};
    });
    doubleClick();
    CHECK(viewer->GetLoads()[0].newtons == Catch::Approx(180.0));
    CHECK(viewer->GetLoads()[0].direction.x == Catch::Approx(-1.0));
    CHECK(list->GetString(0) == wxString::FromUTF8("\u2190 180.0 N"));

    // Escape leaves it where it is, and the selection as it was.
    viewer->Select({0, 1});
    CHECK_FALSE(pressEscape(window.get()));
    CHECK(viewer->GetSelectedIndices().size() == 2);
    CHECK_FALSE(page->EndMove());
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: Escape with only a selection or only a tool", "[integration][ui][main_window][selection]")
{
    viewer->SelectOnly(1);
    CHECK_FALSE(pressEscape(window.get()));
    CHECK(viewer->GetSelectedIndices().empty());

    openMove();
    CHECK_FALSE(pressEscape(window.get()));
    CHECK(toolbar->GetActiveTool() == TransformToolbar::ActiveTool::None);
}

namespace
{
    // A language change, with the reload question answered by `reload`;
    // records the pending task counts it was asked with.
    class LanguageWindowFixture : public MainWindowFixture
    {
      public:
        LanguageWindowFixture()
        {
            window->SetConfirmReload([this](std::size_t pending) {
                asked.push_back(pending);
                return reload;
            });
        }

        // Sets the language, then lets the question come (it waits for set() to return).
        void changeLanguage(const std::string& language)
        {
            platform::settings::SettingsRegistry::getInstance().set(platform::locale::kLanguageSetting, language);
            tests::support::pumpUntil([this] { return !asked.empty(); });
        }

        bool                     reload = true;
        std::vector<std::size_t> asked;
    };
} // namespace

TEST_CASE("MainWindow: the workshop goes with its button and the printer", "[integration][ui][main_window][workshop]")
{
    const RegisteredFactories                            factories;
    tests::support::ScopedFrame<ui::windows::MainWindow> window;
    window.showAndWait();
    auto& settings = platform::settings::SettingsRegistry::getInstance();
    auto* viewer   = findDescendant<ModelViewerPanel>(window.get());
    auto* button   = findDescendant<TransformToolbar>(window.get())->GetSceneButton();
    auto* page     = findDescendant<ui::panels::SectionPanel>(window.get());
    REQUIRE(button->GetValue()); // on by default
    CHECK(settings.isOn(ui::framework::occt::kWorkshopSetting));
    const auto isThere = [viewer, canvas = findDescendant<wxGLCanvas>(viewer)] {
        canvas->Refresh();
        canvas->Update(); // its first paint makes the viewport
        viewer->FitAll();
        return viewer->GetWorkshop() != nullptr && viewer->GetWorkshop()->isSettled();
    };
    const auto settle = [&] { return tests::support::pumpUntil(isThere, std::chrono::seconds(60)); };
    REQUIRE(settle());
    CHECK(viewer->GetWorkshop()->workshop()->plan.top.x == page->GetOptions().volume.width);

    // Another printer: its plate, and every page knows.
    auto* picker = findDescendant<TransformToolbar>(window.get())->GetPrinterPicker();
    CHECK(findDescendant<wxChoice>(picker)->GetCount() > 50); // the catalog is found
    auto* width = findDescendant<wxSpinCtrlDouble>(picker->GetSizePanel());
    REQUIRE(width != nullptr);
    width->SetValue(310.0);
    wxSpinDoubleEvent edited(wxEVT_SPINCTRLDOUBLE, width->GetId(), 310.0);
    edited.SetEventObject(width);
    width->ProcessWindowEvent(edited);
    REQUIRE(settle());
    CHECK(viewer->GetWorkshop()->workshop()->plan.top.x == 310.0);
    CHECK(page->GetOptions().volume.width == 310.0);
    CHECK(findDescendant<ui::panels::PrintPanel>(window.get())->GetSettings().volume.width == 310.0);

    button->SetValue(false);
    wxCommandEvent clicked(wxEVT_TOGGLEBUTTON, button->GetId());
    clicked.SetEventObject(button);
    button->ProcessWindowEvent(clicked);
    CHECK_FALSE(settings.isOn(ui::framework::occt::kWorkshopSetting));
    CHECK_FALSE(viewer->GetWorkshop()->isOn());

    settings.set(ui::framework::occt::kWorkshopSetting, "1"); // from the settings
    CHECK(button->GetValue());
    CHECK(viewer->GetWorkshop()->isOn());
}

TEST_CASE("MainWindow: reloading for a new language keeps the models", "[integration][ui][main_window][locale]")
{
    // Not a ScopedFrame: the window destroys itself when it reloads.
    const RegisteredFactories factories;
    auto*                     window = new ui::windows::MainWindow();
    window->Show();
    // The canvas, not the window: on GTK, that one says so before there is anything to draw in.
    REQUIRE(tests::support::pumpUntil([&] { return findDescendant<wxGLCanvas>(window)->IsShownOnScreen(); }));
    std::vector<std::size_t> asked;
    window->SetConfirmReload([&](std::size_t pending) {
        asked.push_back(pending);
        return true;
    });
    auto* viewer = findDescendant<ModelViewerPanel>(window);
    REQUIRE(viewer != nullptr);
    const auto settle = [](ModelViewerPanel* panel) {
        return tests::support::pumpUntil([&] { return panel->tasks().idle(); });
    };
    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(settle(viewer));
    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(settle(viewer));
    viewer->setTransform(0, {5.0, 0.0, 0.0, 0.0, 0.0, 90.0});
    REQUIRE(settle(viewer));
    viewer->SetModelVisibility(1, false);
    viewer->SelectOnly(0);
    // Orbit and zoom, away from where framing the models would put the camera.
    auto* canvas = findDescendant<wxGLCanvas>(viewer);
    REQUIRE(canvas != nullptr);
    const auto sendMouse = [canvas](wxEventType type, int x, int y, int wheelRotation = 0) {
        wxMouseEvent event(type);
        event.SetEventObject(canvas);
        event.SetPosition(wxPoint(x, y));
        event.m_x             = x;
        event.m_y             = y;
        event.m_leftDown      = type == wxEVT_MOTION;
        event.m_wheelRotation = wheelRotation;
        event.m_wheelDelta    = 120;
        canvas->HandleWindowEvent(event);
    };
    sendMouse(wxEVT_LEFT_DOWN, 100, 100);
    sendMouse(wxEVT_MOTION, 140, 120);
    sendMouse(wxEVT_MOTION, 180, 140);
    sendMouse(wxEVT_LEFT_UP, 180, 140);
    sendMouse(wxEVT_MOUSEWHEEL, 100, 100, 240);
    const auto ids   = viewer->GetModelIds();
    const auto names = viewer->GetModelNames();
    const auto eye   = viewer->CameraEye();
    // Rotate open, and the settings page, where the language is picked.
    auto* toolbar = findDescendant<TransformToolbar>(window);
    auto* dock    = findDescendant<ui::panels::SideDock>(window);
    REQUIRE(toolbar != nullptr);
    REQUIRE(dock != nullptr);
    toolbar->OpenTool(TransformToolbar::ActiveTool::Rotate);
    REQUIRE(toolbar->GetActiveTool() == TransformToolbar::ActiveTool::Rotate);
    dock->Open(findDescendant<ui::panels::SettingsPanel>(window));
    REQUIRE(tests::support::pumpUntilLaidOut(canvas));
    // Measured with the dock open: it narrows the viewport.
    const auto   corner     = viewer->ProjectToCanvas(gp_Pnt(10.0, 10.0, 10.0));
    const wxSize canvasSize = canvas->GetClientSize();
    const wxSize clientSize = window->GetClientSize();

    platform::settings::SettingsRegistry::getInstance().set(platform::locale::kLanguageSetting, "fr");
    ui::windows::MainWindow* reloaded = nullptr;
    REQUIRE(tests::support::pumpUntil([&] {
        reloaded = dynamic_cast<ui::windows::MainWindow*>(wxTheApp->GetTopWindow());
        return reloaded != nullptr && reloaded != window;
    }));
    CHECK(asked == std::vector<std::size_t>{0});
    CHECK(platform::locale::LocaleManager::get().getLanguage() == "fr");
    CHECK(reloaded->GetMenuBar()->FindMenu("Fichier") != wxNOT_FOUND);

    auto* moved = findDescendant<ModelViewerPanel>(reloaded);
    REQUIRE(moved != nullptr);
    REQUIRE(tests::support::pumpUntil([&] { return moved->GetModelIds().size() == 2; }));
    CHECK(moved->GetModelIds() == ids);
    CHECK(moved->GetModelNames() == names);
    CHECK(moved->GetModelVisibility() == std::vector<bool>{true, false});
    CHECK(moved->GetTransform(0).moveX == 5.0);
    CHECK(moved->GetTransform(0).rotateZ == 90.0);
    CHECK(moved->GetSelectedIndices() == std::vector<int>{0});
    CHECK(moved->IsHighlighted(0));
    for (std::size_t axis = 0; axis < 3; ++axis)
        CHECK(std::abs(moved->CameraEye()[axis] - eye[axis]) < 1e-6);
    REQUIRE(tests::support::pumpUntilLaidOut(findDescendant<wxGLCanvas>(moved)));
    const auto movedCorner = moved->ProjectToCanvas(gp_Pnt(10.0, 10.0, 10.0));
    INFO("canvas " << canvasSize.x << "x" << canvasSize.y << " -> " << findDescendant<wxGLCanvas>(moved)->GetClientSize().x << "x"
                   << findDescendant<wxGLCanvas>(moved)->GetClientSize().y << ", window client " << clientSize.x << "x"
                   << clientSize.y << " -> " << reloaded->GetClientSize().x << "x" << reloaded->GetClientSize().y);
    // 2 px: on GTK the same camera and canvas size can still project a pixel
    // or two apart in the new view.
    CHECK(std::abs(movedCorner.x - corner.x) <= 2);
    CHECK(std::abs(movedCorner.y - corner.y) <= 2);
    auto* movedToolbar = findDescendant<TransformToolbar>(reloaded);
    auto* movedDock    = findDescendant<ui::panels::SideDock>(reloaded);
    REQUIRE(movedToolbar != nullptr);
    REQUIRE(movedDock != nullptr);
    CHECK(movedToolbar->GetActiveTool() == TransformToolbar::ActiveTool::Rotate);
    CHECK(dynamic_cast<ui::panels::SettingsPanel*>(movedDock->CurrentPage()) != nullptr);
    CHECK(movedDock->IsOpenedManually());
    // New models never take a carried-over id.
    REQUIRE(moved->loadFile(kCube));
    REQUIRE(settle(moved));
    REQUIRE(moved->GetModelIds().size() == 3);
    CHECK(moved->GetModelIds()[2] > std::max(ids[0], ids[1]));

    reloaded->Destroy();
    tests::support::pumpEvents();
}

TEST_CASE_METHOD(LanguageWindowFixture, "MainWindow: \"Later\" keeps the window and its language", "[integration][ui][main_window][locale]")
{
    reload = false;
    changeLanguage("de");

    CHECK(asked == std::vector<std::size_t>{0});
    CHECK(wxTheApp->GetTopWindow() == window.get());
    CHECK(platform::locale::LocaleManager::get().getLanguage() == "en");
}

TEST_CASE_METHOD(LanguageWindowFixture, "MainWindow: no reload while tasks are pending", "[integration][ui][main_window][locale]")
{
    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(settle());
    hold();
    changeLanguage("es");

    CHECK(asked == std::vector<std::size_t>{1});
    CHECK(platform::locale::LocaleManager::get().getLanguage() == "en");
    viewer->tasks().cancelAllAndWait();
}

TEST_CASE_METHOD(LanguageWindowFixture, "MainWindow: no question when the language shown doesn't change", "[integration][ui][main_window][locale]")
{
    changeLanguage("en");
    tests::support::pumpEvents();

    CHECK(asked.empty());
}

TEST_CASE_METHOD(MainWindowFixture, "MainWindow: Edit menu, buttons and shortcuts undo and redo", "[integration][ui][main_window][history]")
{
    wxMenuBar* menuBar = window->GetMenuBar();
    REQUIRE(menuBar->FindMenu("Edit") != wxNOT_FOUND);
    wxMenuItem* undoItem = menuBar->FindItem(ids::history::kUndo);
    wxMenuItem* redoItem = menuBar->FindItem(ids::history::kRedo);
    REQUIRE(undoItem != nullptr);
    REQUIRE(redoItem != nullptr);
    CHECK(undoItem->GetItemLabel().AfterFirst('\t') == "Ctrl+Z");

    auto* undoButton = toolbar->GetUndoButton();
    auto* redoButton = toolbar->GetRedoButton();
    REQUIRE(undoButton != nullptr);
    REQUIRE(redoButton != nullptr);
    const auto refresh = [this] { window->UpdateWindowUI(wxUPDATE_UI_RECURSE); };
    const auto click   = [](wxToggleButton* button) {
        button->SetValue(true);
        wxCommandEvent event(wxEVT_TOGGLEBUTTON, button->GetId());
        event.SetEventObject(button);
        event.SetInt(1);
        button->HandleWindowEvent(event);
        CHECK_FALSE(button->GetValue()); // pops back up
    };
    const auto press = [this](int keyCode, bool shift) {
        wxKeyEvent event(wxEVT_CHAR_HOOK);
        event.m_keyCode = keyCode;
        event.SetControlDown(true);
        event.SetShiftDown(shift);
        event.SetEventObject(window.get());
        window->ProcessWindowEvent(event);
    };

    refresh();
    CHECK_FALSE(undoButton->IsEnabled());
    CHECK_FALSE(redoButton->IsEnabled());

    REQUIRE(viewer->loadFile(kCube));
    REQUIRE(settle());
    refresh();
    CHECK(undoButton->IsEnabled());
    CHECK_FALSE(redoButton->IsEnabled());

    click(undoButton);
    CHECK_FALSE(viewer->hasModel());
    refresh();
    CHECK_FALSE(undoButton->IsEnabled());
    CHECK(redoButton->IsEnabled());
    CHECK_FALSE(findDescendant<wxToggleButton>(toolbar)->IsEnabled());

    click(redoButton);
    CHECK(viewer->hasModel());
    CHECK(findDescendant<wxToggleButton>(toolbar)->IsEnabled()); // the toolbar follows the models

    press('Z', false);
    CHECK_FALSE(viewer->hasModel());
#if defined(__WXMSW__)
    press('Y', false);
#else
    press('Z', true);
#endif
    CHECK(viewer->hasModel());

    sendMenuCommand(window.get(), ids::history::kUndo);
    CHECK_FALSE(viewer->hasModel());
    sendMenuCommand(window.get(), ids::history::kUndo); // nothing left: harmless
    CHECK_FALSE(viewer->hasModel());
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: undoing a deletion of several models is one step", "[integration][ui][main_window][selection][history]")
{
    viewer->SelectOnly(0);
    viewer->ToggleSelected(1);
    window->DeleteModels(viewer->GetSelectedIndices());
    REQUIRE(settle());
    REQUIRE_FALSE(viewer->hasModel());

    REQUIRE(viewer->Undo());
    CHECK(viewer->GetModelNames() == std::vector<wxString>{"cube.stl", "cube.stl (2)"});
    CHECK(combo->GetCount() == 3); // the dropdown lists them again
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: parts are put together with clicks in the 3D view", "[integration][ui][main_window][edit]")
{
    auto* page = findDescendant<ui::panels::EditPanel>(window.get());
    REQUIRE(page != nullptr);
    findDescendant<ui::panels::SideDock>(window.get())->Open(page);
    viewer->setTransform(1, {3.0, 0.0, 1.0, 180.0, 0.0, 0.0}); // beside the other, upside down
    REQUIRE(settle());
    viewer->FitAll();
    auto*      tool = findDescendant<wxToggleButton>(page); // the first one
    const auto use  = [&] {
        tool->SetValue(true);
        wxCommandEvent event(wxEVT_TOGGLEBUTTON, tool->GetId());
        event.SetEventObject(tool);
        event.SetInt(1);
        tool->HandleWindowEvent(event);
    };
    const auto click = [&](const gp_Pnt& at) { viewer->SimulateClick(viewer->ProjectToCanvas(at), false); };
    use();
    click(gp_Pnt(3.5, -0.5, 1.0));
    click(gp_Pnt(0.5, 0.5, 1.0));
    REQUIRE(settle());
    CHECK(viewer->GetBounds({1})->min.z == Catch::Approx(1.0).margin(1e-4)); // on top of it
    CHECK(viewer->GetBounds({1})->min.x == Catch::Approx(0.0).margin(1e-3));
    CHECK(viewer->GetSelectedIndices().size() == 2);

    // Escape ends the tool first, then the selection.
    const auto escape = [this] {
        wxKeyEvent key(wxEVT_CHAR_HOOK);
        key.m_keyCode = WXK_ESCAPE;
        key.SetEventObject(window.get());
        window->ProcessWindowEvent(key);
    };
    escape();
    CHECK_FALSE(tool->GetValue());
    CHECK(viewer->GetSelectedIndices().size() == 2);
    escape();
    CHECK(viewer->GetSelectedIndices().empty());
    REQUIRE(viewer->Undo());
    CHECK(viewer->GetBounds({1})->min.x == Catch::Approx(3.0).margin(1e-4));
    use(); // and the window closes with it on
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: a click on a model offers what can be done with it", "[integration][ui][main_window][click_menu]")
{
    viewer->setTransform(1, {3.0, 0.0, 0.0, 0.0, 0.0, 0.0});
    REQUIRE(settle());
    viewer->FitAll();
    std::vector<wxString> labels;
    wxString              title;
    wxString              choice; // "Show/name": in the submenu
    onMenu = [&](wxMenu& menu) {
        title = menu.GetTitle();
        labels.clear();
        for (const auto* item : menu.GetMenuItems())
            if (!item->IsSeparator())
                labels.push_back(item->GetItemLabelText());
        wxString  rest;
        const int id = menu.FindItem(choice.BeforeFirst('/', &rest));
        if (id == wxNOT_FOUND)
            return; // closed without a choice
        wxMenu* owner = &menu;
        int     item  = id;
        if (!rest.empty())
        {
            owner = menu.FindItem(id)->GetSubMenu();
            item  = owner->FindItem(rest);
        }
        owner->SendEvent(item);
    };
    const auto click = [&](double x, const wxString& chosen, bool toggle = false) {
        choice = chosen;
        title.clear();
        viewer->SimulateClick(viewer->ProjectToCanvas(gp_Pnt(x + 0.5, 0.5, 1.0)), toggle);
        tests::support::pumpEvents();
        tests::support::pumpEvents(); // what was chosen comes once the menu is gone
    };
    const auto names = viewer->GetModelNames();
    const auto has   = [&](const char* label) { return std::ranges::find(labels, wxString(label)) != labels.end(); };

    click(0.0, "");
    CHECK(title == names[0]);
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{0}); // selected as well
    for (const char* label : {"Hide", "Show only", "Zoom in on it", "Move", "Rotate", "Scale", "Paint", "Shape and assemble", "Split for printing", "Duplicate", "Delete"})
    {
        CAPTURE(label);
        CHECK(has(label));
    }
    CHECK_FALSE(has("Show all")); // nothing is hidden

    // Hidden, it can't be clicked: the others bring it back.
    click(0.0, "Hide");
    CHECK(viewer->GetModelVisibility() == std::vector<bool>{false, true});
    click(3.0, "Show/" + names[0]);
    CHECK(has("Show all"));
    CHECK(viewer->GetModelVisibility() == std::vector<bool>{true, true});
    click(3.0, "Show only");
    CHECK(viewer->GetModelVisibility() == std::vector<bool>{false, true});
    click(3.0, "Show all");
    CHECK(viewer->GetModelVisibility() == std::vector<bool>{true, true});

    click(0.0, "Split for printing");
    CHECK(findDescendant<ui::panels::SectionPanel>(window.get())->IsShownOnScreen());
    click(0.0, "Shape and assemble");
    CHECK(findDescendant<ui::panels::EditPanel>(window.get())->IsShownOnScreen());

    // Clicks that add to the selection, or are for a tool, open nothing.
    click(3.0, "", true);
    CHECK(title.empty());
    CHECK(viewer->GetSelectedIndices().size() == 2);
    click(0.0, "Scale");
    CHECK(toolbar->GetActiveTool() == TransformToolbar::ActiveTool::Scale);
    click(3.0, "Hide");
    CHECK(title.empty());
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{1});
    toolbar->CloseActiveTool();

    answer = true;
    click(3.0, "Delete");
    REQUIRE(settle());
    CHECK(asked.size() == 1);
    CHECK(viewer->GetModelNames() == std::vector{names[0]});

    auto& settings = platform::settings::SettingsRegistry::getInstance();
    settings.set(ui::framework::occt::kClickMenuSetting, "0");
    click(0.0, "Hide");
    settings.reset(ui::framework::occt::kClickMenuSetting);
    CHECK(title.empty());
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{0});
}

TEST_CASE_METHOD(SelectionWindowFixture, "MainWindow: Ctrl/Cmd+A selects every model, but not from a text field", "[integration][ui][main_window][selection][shortcuts]")
{
    REQUIRE(platform::settings::SettingsRegistry::getInstance().get("keys.select_all") == "Ctrl+A");
    const auto pressA = [this] {
        wxKeyEvent key(wxEVT_CHAR_HOOK);
        key.m_keyCode = 'A';
        key.SetControlDown(true);
        key.SetEventObject(window.get());
        window->ProcessWindowEvent(key);
    };

    openMove(); // shows the fields
    if (!tests::support::focusAndWait(toolbar->GetMoveX()))
        SKIP("the window manager never activated the test window");
    REQUIRE(ui::framework::wx::events::isTypingField(wxWindow::FindFocus()));
    pressA();
    CHECK(viewer->GetSelectedIndices().empty()); // the field's text instead

    viewer->SetFocus();
    tests::support::pumpEvents();
    pressA();
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{0, 1});
    CHECK(toolbar->GetTargetIndex() == ModelViewerPanel::kSelectionTarget);

    // Hidden models only with "include hidden" on.
    auto& settings = platform::settings::SettingsRegistry::getInstance();
    REQUIRE_FALSE(settings.isOn(ui::panels::kIncludeHiddenSetting));
    viewer->SetModelVisibility(1, false);
    viewer->ClearSelection();
    pressA();
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{0});

    settings.set(ui::panels::kIncludeHiddenSetting, "1");
    pressA();
    CHECK(viewer->GetSelectedIndices() == std::vector<int>{0, 1});
    settings.reset(ui::panels::kIncludeHiddenSetting);

    viewer->SetModelVisibility(0, false); // nothing visible: nothing to select
    viewer->ClearSelection();
    pressA();
    CHECK(viewer->GetSelectedIndices().empty());
}
