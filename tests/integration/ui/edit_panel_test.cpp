#include "application/service/scene_service.hpp"
#include "application/tasks/scene_editor.hpp"
#include "application/tasks/task_manager.hpp"
#include "geometry/section/mesh.hpp"
#include "platform/settings/settings_registry.hpp"
#include "support/meshes.hpp"
#include "support/wx_helpers.hpp"
#include "ui/panels/edit_panel/edit_panel.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/tglbtn.h>

using application::service::ModelId;
using application::service::SceneService;
using application::service::SurfacePoint;
using application::service::Vec3;
using Catch::Approx;
using platform::settings::SettingsRegistry;
using tests::support::findDescendants;
using tests::support::makeBox;
using tests::support::ScopedFrame;
using ui::panels::EditPanel;

namespace
{
    // The page on a scene without a 3D view.
    struct EditPanelFixture
    {
        SceneService                           scene;
        application::tasks::SceneServiceEditor editor{scene};
        application::tasks::TaskManager        manager;
        EditPanel*                             panel = nullptr;
        EditPanel::Picked                      picked;
        std::vector<ModelId>                   selected;
        std::optional<ModelId>                 aside;
        std::vector<Vec3>                      points;
        std::vector<std::size_t>               mirrored;
        ScopedFrame<>                          frame{nullptr, wxID_ANY, "EditPanel test", wxDefaultPosition, wxSize(400, 900)}; // goes first

        EditPanelFixture()
        {
            forget();
            EditPanel::Actions actions;
            actions.selected = [this] {
                std::vector<EditPanel::Part> parts;
                for (const auto id : selected)
                    parts.push_back({id, wxString::FromUTF8(scene.find(id)->name)});
                return parts;
            };
            actions.bounds = [this](const std::vector<ModelId>& models) {
                application::service::Box3 all;
                for (const auto& model : scene.models())
                    if (models.empty() || std::ranges::find(models, model.id) != models.end())
                        all.add(application::service::boxAround(model.shape, application::service::placementOf(model.transform)));
                return all.empty() ? std::nullopt : std::optional(all);
            };
            actions.edit       = [this](const EditPanel::MakeTask& make) { manager.submit(make(scene, editor)); };
            actions.mirror     = [this](std::size_t axis) { mirrored.push_back(axis); };
            actions.select     = [this](const std::vector<ModelId>& models) { select(models); };
            actions.pick       = [this](EditPanel::Picked told) { picked = std::move(told); };
            actions.showPoints = [this](const std::vector<Vec3>& shown) { points = shown; };
            actions.setAside   = [this](std::optional<ModelId> model) { aside = model; };
            panel              = new EditPanel(frame.get(), std::move(actions));
            frame.showAndWait();
        }

        ~EditPanelFixture()
        {
            forget();
        }

        EditPanelFixture(const EditPanelFixture&)            = delete;
        EditPanelFixture& operator=(const EditPanelFixture&) = delete;
        EditPanelFixture(EditPanelFixture&&)                 = delete;
        EditPanelFixture& operator=(EditPanelFixture&&)      = delete;

        static void forget()
        {
            for (const char* key : {ui::panels::kEditJointSetting, ui::panels::kEditJointSizeSetting, ui::panels::kEditJointLengthSetting, ui::panels::kEditClearanceSetting,
                                    ui::panels::kEditDrillDiameterSetting, ui::panels::kEditDrillDepthSetting})
                SettingsRegistry::getInstance().reset(key);
        }

        ModelId add(const std::string& name, const geometry::section::Mesh& mesh, const application::service::Transform& where = {})
        {
            scene.add(name, geometry::section::toShape(mesh));
            scene.setTransform(static_cast<int>(scene.size()) - 1, where);
            return scene.models().back().id;
        }

        void select(const std::vector<ModelId>& models)
        {
            selected = models;
            panel->RefreshSelection();
        }

        template <typename Control>
        Control* labelled(const char* label) const
        {
            for (auto* control : findDescendants<Control>(panel))
                if (control->GetLabelText() == wxString::FromUTF8(label))
                    return control;
            FAIL("no control says " << label);
            return nullptr;
        }

        void press(const char* label) const
        {
            auto* button = labelled<wxButton>(label);
            REQUIRE(button->IsEnabled());
            wxCommandEvent event(wxEVT_BUTTON, button->GetId());
            event.SetEventObject(button);
            button->ProcessWindowEvent(event);
        }

        void toggle(const char* label, bool on = true) const
        {
            auto* button = labelled<wxToggleButton>(label);
            REQUIRE(button->IsEnabled());
            button->SetValue(on);
            wxCommandEvent event(wxEVT_TOGGLEBUTTON, button->GetId());
            event.SetEventObject(button);
            event.SetInt(on ? 1 : 0);
            button->ProcessWindowEvent(event);
        }

        static void choose(wxChoice* choice, int row)
        {
            choice->SetSelection(row);
            wxCommandEvent event(wxEVT_CHOICE, choice->GetId());
            event.SetEventObject(choice);
            event.SetInt(row);
            choice->ProcessWindowEvent(event);
        }

        // A choice that lists this.
        wxChoice* choiceOf(const char* item, std::size_t nth = 0) const
        {
            for (auto* choice : findDescendants<wxChoice>(panel))
                if (choice->FindString(item) != wxNOT_FOUND && nth-- == 0)
                    return choice;
            FAIL("no choice has " << item);
            return nullptr;
        }

        bool says(const std::string& text) const
        {
            return std::ranges::any_of(findDescendants<wxStaticText>(panel), [&](const wxStaticText* shown) {
                wxString label = shown->GetLabelText();
                label.Replace("\n", " "); // wrapped
                return label.Contains(wxString::FromUTF8(text));
            });
        }

        application::service::Box3 boxOf(ModelId id) const
        {
            const auto* model = scene.find(id);
            return application::service::boxAround(model->shape, application::service::placementOf(model->transform));
        }

        double volumeOf(ModelId id) const
        {
            return geometry::section::volumeOf(geometry::section::fromShape(scene.find(id)->shape));
        }
    };
} // namespace

TEST_CASE_METHOD(EditPanelFixture, "Edit page: two sides are put together with two clicks", "[integration][ui][edit]")
{
    const auto base = add("base", makeBox({0, 0, 0}, {40, 30, 20}));
    const auto lid  = add("lid", makeBox({0, 0, 0}, {40, 30, 10}), {.moveX = 100});
    CHECK_FALSE(labelled<wxButton>("Turn it by 90°")->IsEnabled());
    toggle("Put two sides together");
    CHECK(says("Click a side of the part to move."));
    REQUIRE(picked);
    picked(lid, {{110, 10, 10}, {0, 0, 1}});
    picked(lid, {{110, 10, 0}, {0, 0, -1}}); // another side of it: that one
    CHECK(points == std::vector<Vec3>{{110, 10, 0}});
    CHECK(says("Now click the side of the other part it goes against."));
    picked(base, {{5, 5, 20}, {0, 0, 1}});
    CHECK(points.empty());
    CHECK(length(boxOf(lid).min - Vec3{0, 0, 20}) < 1e-3);
    CHECK(selected == std::vector{base, lid});
    CHECK(choiceOf("base")->GetStringSelection() == "base"); // joints are placed on the one that stayed
    CHECK(says("Done. Both are selected"));

    press("Turn it by 90°");
    CHECK(boxOf(lid).size().x == Approx(30.0));
    CHECK(boxOf(lid).min.z == Approx(20.0));

    toggle("Put two sides together", false);
    CHECK_FALSE(picked);
}

TEST_CASE_METHOD(EditPanelFixture, "Edit page: a click makes a joint in both parts", "[integration][ui][edit]")
{
    const auto base = add("base", makeBox({0, 0, 0}, {40, 30, 20}));
    const auto lid  = add("lid", makeBox({0, 0, 20}, {40, 30, 40}));
    CHECK_FALSE(labelled<wxToggleButton>("Place joints")->IsEnabled());
    CHECK(says("Select the two parts to join first."));
    select({lid, base});
    choose(choiceOf("base"), 1); // the peg goes there
    toggle("Place joints");
    CHECK(aside == lid); // it hides where they touch
    CHECK(says("Click on base where the joint goes."));

    const double before = volumeOf(lid);
    picked(lid, {{12, 15, 40}, {0, 0, 1}}); // not that one
    CHECK(volumeOf(lid) == Approx(before));
    picked(base, {{12, 15, 20}, {0, 0, 1}});
    CHECK(says("1 joint(s) made in both parts."));
    CHECK(boxOf(base).max.z == Approx(28.0));
    CHECK(volumeOf(lid) < before);
    picked(base, {{28, 15, 20}, {0, 0, 1}});
    CHECK(says("2 joint(s) made in both parts."));
    picked(base, {{1, 15, 20}, {0, 0, 1}}); // too close to the edge
    CHECK(says("there is no room for that joint there"));

    // Magnets are thin.
    choose(choiceOf("Magnets"), 3);
    picked(base, {{20, 8, 20}, {0, 0, 1}});
    CHECK(says("3 joint(s) made in both parts."));

    // It ends with the selection, and the other part is drawn again.
    select({base});
    CHECK_FALSE(aside);
    CHECK_FALSE(picked);
    CHECK_FALSE(labelled<wxToggleButton>("Place joints")->GetValue());
}

TEST_CASE_METHOD(EditPanelFixture, "Edit page: adds shapes beside what there is", "[integration][ui][edit]")
{
    press("Add");
    REQUIRE(scene.size() == 1);
    CHECK(boxOf(scene.ids()[0]).center().x == Approx(0.0).margin(1e-6));
    choose(choiceOf("Tube"), 4);
    CHECK(says("Hole (mm)"));
    press("Add"); // its hole is as wide as it is: that is put right
    CHECK(scene.size() == 1);
    press("Add");
    REQUIRE(scene.size() == 2);
    CHECK(boxOf(scene.ids()[1]).min.x == Approx(20.0));
    CHECK(scene.names()[1] == "Tube");
}

TEST_CASE_METHOD(EditPanelFixture, "Edit page: drills, lays flat and mirrors", "[integration][ui][edit]")
{
    const auto block = add("block", makeBox({0, 0, 0}, {40, 30, 20}), {.moveZ = 5});
    toggle("Drill holes");
    picked(block, {{20, 15, 25}, {0, 0, 1}});
    CHECK(says("Drilled. Click for another hole."));
    const double blind = volumeOf(block);
    CHECK(blind < 24'000.0);
    auto*          through = labelled<wxCheckBox>("All the way through");
    wxCommandEvent event(wxEVT_CHECKBOX, through->GetId());
    through->SetValue(true);
    event.SetEventObject(through);
    event.SetInt(1);
    through->ProcessWindowEvent(event);
    picked(block, {{30, 15, 25}, {0, 0, 1}});
    CHECK(blind - volumeOf(block) == Approx(2.0 * (24'000.0 - blind)).epsilon(1e-3)); // twice as deep

    toggle("Lay a side flat"); // instead
    CHECK_FALSE(labelled<wxToggleButton>("Drill holes")->GetValue());
    picked(block, {{40, 10, 10}, {1, 0, 0}});
    CHECK(boxOf(block).min.z == Approx(0.0).margin(1e-5));
    CHECK(boxOf(block).max.z == Approx(40.0));

    CHECK_FALSE(labelled<wxButton>("Mirror Y")->IsEnabled());
    select({block});
    press("Mirror Y");
    CHECK(mirrored == std::vector<std::size_t>{1});
}

TEST_CASE_METHOD(EditPanelFixture, "Edit page: subtracts from the model picked", "[integration][ui][edit]")
{
    const auto base = add("base", makeBox({0, 0, 0}, {40, 30, 20}));
    const auto post = add("post", makeBox({10, 10, -5}, {20, 20, 25}));
    CHECK_FALSE(labelled<wxButton>("Subtract the others")->IsEnabled());
    CHECK(says("Select two models or more first."));
    select({post, base});
    CHECK_FALSE(says("Select two models or more first."));
    choose(choiceOf("base", 1), 1);
    labelled<wxCheckBox>("Keep the others")->SetValue(true);
    press("Subtract the others");
    CHECK(says("\"base\" was changed."));
    CHECK(volumeOf(base) == Approx(22'000.0));
    CHECK(scene.size() == 2);
    press("Subtract the others"); // nothing is left to take out
    CHECK(says("there is nothing to take out"));
    press("Keep what is in all");
    CHECK(says("these models have nothing in common"));
    CHECK(volumeOf(post) == Approx(3000.0));
}

TEST_CASE_METHOD(EditPanelFixture, "Edit page: measures between two clicks", "[integration][ui][edit]")
{
    const auto block = add("block", makeBox({0, 0, 0}, {40, 30, 20}));
    toggle("Measure between two points");
    picked(block, {{0, 0, 20}, {0, 0, 1}});
    CHECK(says("Click another point."));
    picked(block, {{40, 30, 0}, {1, 0, 0}});
    CHECK(points.size() == 2);
    CHECK(says("53.85 mm"));
    CHECK(says("Between the sides: 90°"));
    CHECK(panel->EndTool());
    CHECK(says("53.85 mm")); // still there to read
    CHECK(points.empty());
    CHECK_FALSE(panel->EndTool());
}
