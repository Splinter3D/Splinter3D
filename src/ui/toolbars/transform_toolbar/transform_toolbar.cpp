#include "transform_toolbar.hpp"

#include "target_list.hpp"
#include "ui/framework/wx/assets/assets.hpp"
#include "ui/framework/wx/ids/ids.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"
#include "ui/icons/Icons.hpp"
#include "ui/widgets/wordmark/wordmark.hpp"

#include <algorithm>
#include <utility>
#include <wx/wupdlock.h>

using ui::framework::wx::locale::tr;
using ui::framework::wx::theme::Role;
using ui::framework::wx::theme::ThemeManager;

namespace ui::toolbars
{
    namespace
    {
        constexpr int kIconSize   = 24; // DIPs
        constexpr int kButtonSide = 62;
        constexpr int kGap        = 5;
    } // namespace

    TransformToolbar::TransformToolbar(wxWindow* parent)
        : wxPanel(parent, wxID_ANY)
    {
        ThemeManager::setRole(this, Role::Bar);
        auto* outerSizer = new wxBoxSizer(wxVERTICAL);
        SetSizer(outerSizer);

        auto* buttonsRow = new wxBoxSizer(wxHORIZONTAL);
        outerSizer->Add(buttonsRow, 0, wxEXPAND);
        buttonsRow->Add(new ui::widgets::Wordmark(this), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(14));
        buttonsRow->AddSpacer(FromDIP(24));

        FieldsControls move;
        AddTool({ActiveTool::Move, MakeToggle(ui::icons::moveSvg, tr("toolbar.transform.move"), tr("toolbar.transform.move_tooltip")),
                 MakeFieldsPanel({"mm", -100000.0, 100000.0, 0.5, 2}, move), move.target},
                buttonsRow);
        move_x_ = move.x;
        move_y_ = move.y;
        move_z_ = move.z;

        FieldsControls rotate;
        AddTool({ActiveTool::Rotate, MakeToggle(ui::icons::rotateSvg, tr("toolbar.transform.rotate"), tr("toolbar.transform.rotate_tooltip")),
                 MakeFieldsPanel({wxString::FromUTF8("°"), -360.0, 360.0, 1.0, 1}, rotate), rotate.target},
                buttonsRow);
        rotate_x_ = rotate.x;
        rotate_y_ = rotate.y;
        rotate_z_ = rotate.z;

        auto* scale = new ScalePanel(this);
        AddTool({ActiveTool::Scale, MakeToggle(ui::icons::scaleSvg, tr("toolbar.transform.scale"), tr("toolbar.transform.scale_tooltip")), scale, scale->GetTargets()}, buttonsRow);
        scale_      = scale;
        auto* paint = new PaintPanel(this);
        AddTool({ActiveTool::Paint, MakeToggle(ui::icons::paintSvg, tr("toolbar.transform.paint"), tr("toolbar.transform.paint_tooltip")), paint, nullptr}, buttonsRow);
        paint_ = paint;

        // At the right end. The clicks and enabled state of the last two go
        // through the frame (see HistoryEvents).
        buttonsRow->AddStretchSpacer();
        printer_ = new PrinterPicker(this, application::service::PrinterCatalog::loadOrEmpty(ui::framework::wx::assets::find(application::service::PrinterCatalog::kAsset)));
        printer_->SetOnSizeShown([this](bool shown) {
            if (shown && GetActiveTool() != ActiveTool::None) // one thing at a time
                CloseActiveTool();
            FitFields();
        });
        buttonsRow->Add(printer_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(2 * kGap));
        outerSizer->Add(printer_->GetSizePanel(), 0, wxEXPAND);
        Bind(wxEVT_SIZE, [this, buttonsRow](wxSizeEvent& event) {
            printer_->TakeRoom(GetClientSize().x - buttonsRow->CalcMin().x);
            event.Skip(); // then lays out
        });
        const auto addAtEnd = [&](wxToggleButton* button) {
            buttonsRow->Add(button, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(kGap));
            return button;
        };
        scene_button_ = addAtEnd(MakeToggle(ui::icons::workshopSvg, tr("toolbar.scene.workshop"), tr("toolbar.scene.workshop_tooltip")));
        undo_button_  = addAtEnd(MakeHistoryButton(ui::framework::wx::ids::history::kUndo, ui::icons::undoSvg,
                                                   tr("toolbar.history.undo"), tr("toolbar.history.undo_tooltip")));
        redo_button_  = addAtEnd(MakeHistoryButton(ui::framework::wx::ids::history::kRedo, ui::icons::redoSvg,
                                                   tr("toolbar.history.redo"), tr("toolbar.history.redo_tooltip")));
        SetEnabled(false);
    }

    void TransformToolbar::AddTool(const Tool& tool, wxSizer* buttons)
    {
        buttons->Add(tool.button, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(kGap));
        GetSizer()->Add(tool.panel, 0, wxEXPAND);
        tool.panel->Hide();
        // One at a time, so "the active tool" is always well-defined for the gizmo.
        tool.button->Bind(wxEVT_TOGGLEBUTTON, [this, id = tool.id](wxCommandEvent& event) {
            ShowTool(event.IsChecked() ? id : ActiveTool::None);
            NotifyActiveToolChanged();
        });
        if (tool.targets != nullptr)
            tool.targets->Bind(wxEVT_COMBOBOX, [this, list = tool.targets](wxCommandEvent&) { OnTargetComboChanged(list); });
        tools_.push_back(tool);
    }

    void TransformToolbar::SetEnabled(bool enabled)
    {
        if (!enabled)
            ShowTool(ActiveTool::None);
        for (const auto& tool : tools_)
        {
            tool.button->Enable(enabled);
            if (tool.targets != nullptr)
                tool.targets->Enable(enabled);
        }
        NotifyActiveToolChanged();
    }

    void TransformToolbar::ResetValues()
    {
        for (auto* field : {move_x_, move_y_, move_z_, rotate_x_, rotate_y_, rotate_z_})
            field->SetValue(0.0);
    }

    const wxComboBox* TransformToolbar::targets() const
    {
        return tools_.front().targets;
    }

    void TransformToolbar::SetTargets(const wxArrayString& modelNames)
    {
        const int      previousTarget = GetTargetIndex();
        const wxString previous       = targets()->GetStringSelection();
        const bool     areNew         = model_names_ != modelNames;
        model_names_                  = modelNames;

        int target = -1;
        if (previousTarget == -2)
            target = -2;
        else if (const int found = model_names_.Index(previous); previousTarget >= 0 && found != wxNOT_FOUND)
            target = found;
        FillTargets(target, areNew);
    }

    void TransformToolbar::SetSelectionCount(std::size_t count)
    {
        selection_count_ = count;
        FillTargets(GetTargetIndex(), false);
    }

    void TransformToolbar::FillTargets(int target, bool areNew)
    {
        wxArrayString all;
        all.Alloc(model_names_.size() + 2);
        all.Add(tr("toolbar.transform.all_models"));
        for (const auto& name : model_names_)
            all.Add(name);
        const auto last = static_cast<unsigned int>(all.size()); // after the models: those selected, if they are several
        if (selection_count_ >= 2)
            all.Add(tr("toolbar.transform.selected", {{"count", wxString::Format("%zu", selection_count_)}}));
        for (const auto& tool : tools_)
        {
            if (tool.targets == nullptr)
                continue;
            if (areNew || tool.targets->GetCount() < last) // all of them: takes long with hundreds of models
            {
                const wxWindowUpdateLocker locker(tool.targets);
                tool.targets->Set(all);
                continue;
            }
            if (tool.targets->GetCount() > last)
                tool.targets->Delete(last);
            if (all.size() > last)
                tool.targets->Append(all.Last());
        }
        SetTargetIndex(target);
    }

    int TransformToolbar::GetTargetIndex() const
    {
        const int selection = targets()->GetSelection();
        if (selection <= 0)
            return -1;
        if (selection_count_ >= 2 && static_cast<std::size_t>(selection) == model_names_.size() + 1)
            return -2;
        return selection - 1;
    }

    void TransformToolbar::SetTargetIndex(int index)
    {
        int entry = 0;
        if (index == -2 && selection_count_ >= 2)
            entry = static_cast<int>(model_names_.size()) + 1;
        else if (index >= 0 && static_cast<std::size_t>(index) < model_names_.size())
            entry = index + 1;
        for (const auto& tool : tools_)
            if (tool.targets != nullptr)
                tool.targets->SetSelection(entry);
    }

    void TransformToolbar::CloseActiveTool()
    {
        ShowTool(ActiveTool::None);
        NotifyActiveToolChanged();
    }

    void TransformToolbar::SetOnTargetChanged(std::function<void(int)> callback)
    {
        on_target_changed_ = std::move(callback);
    }

    TransformToolbar::ActiveTool TransformToolbar::GetActiveTool() const
    {
        const auto pressed = std::ranges::find_if(tools_, [](const Tool& tool) { return tool.button->GetValue(); });
        return pressed != tools_.end() ? pressed->id : ActiveTool::None;
    }

    wxToggleButton* TransformToolbar::GetButton(ActiveTool tool) const
    {
        const auto found = std::ranges::find(tools_, tool, &Tool::id);
        return found != tools_.end() ? found->button : nullptr;
    }

    void TransformToolbar::OpenTool(ActiveTool tool)
    {
        if (tool == ActiveTool::None)
        {
            CloseActiveTool();
            return;
        }
        if (!GetButton(tool)->IsEnabled())
            return;
        ShowTool(tool);
        NotifyActiveToolChanged();
    }

    void TransformToolbar::SetOnActiveToolChanged(std::function<void(ActiveTool)> callback)
    {
        on_active_tool_changed_ = std::move(callback);
    }

    void TransformToolbar::NotifyActiveToolChanged()
    {
        if (on_active_tool_changed_)
            on_active_tool_changed_(GetActiveTool());
    }

    void TransformToolbar::OnTargetComboChanged(const wxComboBox* source)
    {
        for (const auto& tool : tools_)
            if (tool.targets != nullptr && tool.targets != source)
                tool.targets->SetSelection(source->GetSelection());

        if (on_target_changed_)
            on_target_changed_(GetTargetIndex());
    }

    wxToggleButton* TransformToolbar::MakeToggle(const char* iconSvg, const wxString& label, const wxString& tooltip)
    {
        auto* button = new wxToggleButton(this, wxID_ANY, label, wxDefaultPosition, FromDIP(wxSize(kButtonSide, kButtonSide)));
        button->SetBitmap(ui::icons::MakeIcon(iconSvg, kIconSize), wxTOP);
        button->SetToolTip(tooltip);
        return button;
    }

    wxToggleButton* TransformToolbar::MakeHistoryButton(int id, const char* iconSvg, const wxString& label, const wxString& tooltip)
    {
        // A toggle button only to look like Move and Rotate: it pops back up
        // at once, and its click goes on to the frame.
        auto* button = MakeToggle(iconSvg, label, tooltip);
        button->SetId(id);
        button->Bind(wxEVT_TOGGLEBUTTON, [button](wxCommandEvent& event) {
            button->SetValue(false);
            event.Skip();
        });
        button->Disable(); // until there is something to undo or redo
        return button;
    }

    wxPanel* TransformToolbar::MakeFieldsPanel(const FieldsRange& range, FieldsControls& out)
    {
        auto* panel = new wxPanel(this, wxID_ANY);
        out.target  = makeTargetList(panel);

        auto*        fieldsSizer = new wxBoxSizer(wxHORIZONTAL);
        const wxSize spinSize    = FromDIP(wxSize(86, -1));
        fieldsSizer->Add(out.target, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(20));

        const auto addAxis = [&](const wxString& axisLabel) {
            fieldsSizer->Add(new wxStaticText(panel, wxID_ANY, axisLabel), 0,
                             wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);

            auto* field = new wxSpinCtrlDouble(panel, wxID_ANY, wxString::Format("%.*f", range.digits, 0.0),
                                               wxDefaultPosition, spinSize, wxSP_ARROW_KEYS,
                                               range.min, range.max, 0.0, range.increment);
            field->SetDigits(static_cast<unsigned int>(range.digits));
            fieldsSizer->Add(field, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
            return field;
        };

        out.x = addAxis("X");
        out.y = addAxis("Y");
        out.z = addAxis("Z");

        fieldsSizer->Add(new wxStaticText(panel, wxID_ANY, range.unit), 0, wxALIGN_CENTER_VERTICAL);

        auto* outerSizer = new wxBoxSizer(wxVERTICAL);
        outerSizer->Add(fieldsSizer, 0, wxALL, 10);
        panel->SetSizer(outerSizer);

        return panel;
    }

    void TransformToolbar::ShowTool(ActiveTool tool)
    {
        for (const auto& each : tools_)
        {
            each.button->SetValue(each.id == tool);
            each.button->Refresh();
            each.panel->Show(each.id == tool);
        }
        if (tool != ActiveTool::None)
            printer_->ShowSize(false);
        FitFields();
    }

    void TransformToolbar::FitFields()
    {
        Layout();
        if (GetParent() != nullptr)
            GetParent()->Layout();
    }

} // namespace ui::toolbars
