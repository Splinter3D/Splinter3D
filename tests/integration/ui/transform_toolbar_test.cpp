#include "support/wx_helpers.hpp"
#include "ui/toolbars/transform_toolbar/transform_toolbar.hpp"

#include <catch2/catch_test_macros.hpp>
#include <vector>
#include <wx/combobox.h>
#include <wx/tglbtn.h>

using tests::support::ScopedFrame;
using ui::toolbars::TransformToolbar;
using ActiveTool = TransformToolbar::ActiveTool;

namespace
{
    std::vector<wxWindow*> childrenOfType(wxWindow* root, const wxClassInfo* type)
    {
        std::vector<wxWindow*> found;
        for (wxWindow* child : root->GetChildren())
        {
            if (child->IsKindOf(type))
                found.push_back(child);
            const auto nested = childrenOfType(child, type);
            found.insert(found.end(), nested.begin(), nested.end());
        }
        return found;
    }

    class ToolbarFixture
    {
      public:
        ToolbarFixture()
            : frame(nullptr, wxID_ANY, "TransformToolbar test")
            , toolbar(new TransformToolbar(frame.get()))
        {
            const auto toggles = childrenOfType(toolbar, wxCLASSINFO(wxToggleButton));
            const auto combos  = childrenOfType(toolbar, wxCLASSINFO(wxComboBox));
            REQUIRE(toggles.size() == 5); // Move, Rotate, Plane cut, Undo and Redo
            REQUIRE(combos.size() == 3);  // two model targets, then plane keep mode
            moveButton   = static_cast<wxToggleButton*>(toggles[0]);
            rotateButton = static_cast<wxToggleButton*>(toggles[1]);
            cutButton    = static_cast<wxToggleButton*>(toggles[2]);
            moveCombo    = static_cast<wxComboBox*>(combos[0]);
            rotateCombo  = static_cast<wxComboBox*>(combos[1]);

            toolbar->SetOnActiveToolChanged([this](ActiveTool tool) { tools.push_back(tool); });
            toolbar->SetOnTargetChanged([this](int index) { targets.push_back(index); });
        }

        // Simulates a user click on a toggle button.
        static void click(wxToggleButton* button)
        {
            button->SetValue(!button->GetValue());
            wxCommandEvent event(wxEVT_TOGGLEBUTTON, button->GetId());
            event.SetEventObject(button);
            event.SetInt(button->GetValue() ? 1 : 0);
            button->HandleWindowEvent(event);
        }

        // Simulates the user picking an entry in a target dropdown.
        static void pick(wxComboBox* combo, int index)
        {
            combo->SetSelection(index);
            wxCommandEvent event(wxEVT_COMBOBOX, combo->GetId());
            event.SetEventObject(combo);
            event.SetInt(index);
            combo->HandleWindowEvent(event);
        }

        ScopedFrame<>           frame;
        TransformToolbar*       toolbar;
        wxToggleButton*         moveButton   = nullptr;
        wxToggleButton*         rotateButton = nullptr;
        wxToggleButton*         cutButton    = nullptr;
        wxComboBox*             moveCombo    = nullptr;
        wxComboBox*             rotateCombo  = nullptr;
        std::vector<ActiveTool> tools;
        std::vector<int>        targets;
    };
} // namespace

TEST_CASE_METHOD(ToolbarFixture, "TransformToolbar: starts disabled with only \"All models\"", "[integration][ui][toolbar]")
{
    CHECK_FALSE(moveButton->IsEnabled());
    CHECK_FALSE(rotateButton->IsEnabled());
    CHECK_FALSE(cutButton->IsEnabled());
    CHECK(toolbar->GetActiveTool() == ActiveTool::None);
    CHECK(toolbar->GetTargetIndex() == -1);
    CHECK(moveCombo->GetCount() == 1);
}

TEST_CASE_METHOD(ToolbarFixture, "TransformToolbar: Move and Rotate are mutually exclusive", "[integration][ui][toolbar]")
{
    toolbar->SetEnabled(true);
    tools.clear();

    click(moveButton);
    CHECK(toolbar->GetActiveTool() == ActiveTool::Move);

    click(rotateButton);
    CHECK(toolbar->GetActiveTool() == ActiveTool::Rotate);
    CHECK_FALSE(moveButton->GetValue());

    click(rotateButton);
    CHECK(toolbar->GetActiveTool() == ActiveTool::None);

    CHECK(tools == std::vector<ActiveTool>{ActiveTool::Move, ActiveTool::Rotate, ActiveTool::None});
}

TEST_CASE_METHOD(ToolbarFixture, "TransformToolbar: plane cut exposes position, rotation and keep mode",
                 "[integration][ui][toolbar][cut]")
{
    toolbar->SetEnabled(true);
    toolbar->SetOnCutPlaneChanged([this](const TransformToolbar::PlaneCutValues& values) {
        targets.push_back(static_cast<int>(values.x));
    });
    toolbar->SetOnCutRequested([this](const TransformToolbar::PlaneCutValues& values) {
        targets.push_back(values.keepMode);
    });

    click(cutButton);
    CHECK(toolbar->GetActiveTool() == ActiveTool::Cut);
    CHECK_FALSE(moveButton->GetValue());
    CHECK_FALSE(rotateButton->GetValue());

    toolbar->SetCutPlanePosition(12, -3, 5);
    toolbar->GetCutRotateY()->SetValue(30);
    toolbar->GetCutKeepMode()->SetSelection(2);
    CHECK(toolbar->GetCutX()->GetValue() == 12);
    CHECK(toolbar->GetCutY()->GetValue() == -3);
    CHECK(toolbar->GetCutZ()->GetValue() == 5);
    CHECK(toolbar->GetCutRotateY()->GetValue() == 30);

    wxCommandEvent apply(wxEVT_BUTTON, toolbar->GetCutApplyButton()->GetId());
    apply.SetEventObject(toolbar->GetCutApplyButton());
    toolbar->GetCutApplyButton()->HandleWindowEvent(apply);
    CHECK(targets.back() == 2);
}

TEST_CASE_METHOD(ToolbarFixture, "TransformToolbar: disabling resets the active tool", "[integration][ui][toolbar]")
{
    toolbar->SetEnabled(true);
    click(moveButton);
    tools.clear();

    toolbar->SetEnabled(false);

    CHECK(toolbar->GetActiveTool() == ActiveTool::None);
    CHECK_FALSE(moveButton->GetValue());
    CHECK(tools == std::vector<ActiveTool>{ActiveTool::None});
}

TEST_CASE_METHOD(ToolbarFixture, "TransformToolbar: targets stay in sync across both dropdowns", "[integration][ui][toolbar]")
{
    wxArrayString names;
    names.Add("a.stl");
    names.Add("b.stl");
    toolbar->SetTargets(names);

    REQUIRE(moveCombo->GetCount() == 3);
    CHECK(moveCombo->GetString(0) == "All models");
    CHECK(toolbar->GetTargetIndex() == -1);

    pick(rotateCombo, 2);

    CHECK(toolbar->GetTargetIndex() == 1);
    CHECK(moveCombo->GetSelection() == 2);
    CHECK(targets == std::vector<int>{1});
}

TEST_CASE_METHOD(ToolbarFixture, "TransformToolbar: SetTargets keeps the selected model if still present", "[integration][ui][toolbar]")
{
    wxArrayString names;
    names.Add("a.stl");
    names.Add("b.stl");
    toolbar->SetTargets(names);
    pick(moveCombo, 2); // b.stl

    names.Insert("new.stl", 0);
    toolbar->SetTargets(names);
    CHECK(moveCombo->GetStringSelection() == "b.stl");
    CHECK(toolbar->GetTargetIndex() == 2);

    names.Remove("b.stl");
    toolbar->SetTargets(names);
    CHECK(toolbar->GetTargetIndex() == -1);
}

TEST_CASE_METHOD(ToolbarFixture, "TransformToolbar: a selection of several models gets its own entry", "[integration][ui][toolbar][selection]")
{
    toolbar->SetEnabled(true);
    wxArrayString names;
    names.Add("a");
    names.Add("b");
    names.Add("c");
    toolbar->SetTargets(names);

    toolbar->SetSelectionCount(2);
    for (wxComboBox* combo : {moveCombo, rotateCombo})
    {
        REQUIRE(combo->GetCount() == 5);
        CHECK(combo->GetString(4) == "2 selected");
    }

    toolbar->SetTargetIndex(-2);
    CHECK(toolbar->GetTargetIndex() == -2);
    CHECK(rotateCombo->GetSelection() == 4);
    CHECK(targets.empty()); // set by the program, not picked

    toolbar->SetSelectionCount(3); // relabelled, still chosen
    CHECK(moveCombo->GetString(4) == "3 selected");
    CHECK(toolbar->GetTargetIndex() == -2);

    toolbar->SetTargets(names); // models reloaded: the entry stays
    CHECK(moveCombo->GetCount() == 5);
    CHECK(toolbar->GetTargetIndex() == -2);

    pick(moveCombo, 4); // picking it reports the group
    CHECK(targets == std::vector<int>{-2});

    toolbar->SetSelectionCount(1); // gone: back to "All models"
    CHECK(moveCombo->GetCount() == 4);
    CHECK(toolbar->GetTargetIndex() == -1);

    toolbar->SetTargetIndex(1);
    CHECK(toolbar->GetTargetIndex() == 1);
    CHECK(rotateCombo->GetSelection() == 2);
    toolbar->SetTargetIndex(-1);
    CHECK(toolbar->GetTargetIndex() == -1);
}

TEST_CASE_METHOD(ToolbarFixture, "TransformToolbar: CloseActiveTool closes the open panel", "[integration][ui][toolbar][selection]")
{
    toolbar->SetEnabled(true);
    click(moveButton);
    REQUIRE(toolbar->GetActiveTool() == ActiveTool::Move);
    tools.clear();

    toolbar->CloseActiveTool();
    CHECK(toolbar->GetActiveTool() == ActiveTool::None);
    CHECK_FALSE(moveButton->GetValue());
    CHECK(tools == std::vector<ActiveTool>{ActiveTool::None});
}
