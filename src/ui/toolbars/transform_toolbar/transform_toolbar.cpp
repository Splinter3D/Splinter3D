#include "transform_toolbar.hpp"

#include "ui/framework/wx/flags/flags.hpp"
#include "ui/framework/wx/ids/ids.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/icons/Icons.hpp"

#include <cmath>
#include <memory>
#include <numbers>
#include <utility>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>

using ui::framework::wx::locale::tr;

namespace ui::toolbars
{
    namespace
    {
        constexpr int kIconSize   = 28;
        constexpr int kButtonSide = 64;

        // Draws a small filled triangle pointing away from (originX,
        // originY) in the given direction, tip located at (originX,
        // originY) + direction * length.
        void DrawArrowhead(wxGraphicsContext& gc,
                           double             tipX,
                           double             tipY,
                           double             angle,
                           double             length,
                           double             width)
        {
            const double halfWidth = width / 2.0;
            const double backX     = tipX - length * std::cos(angle);
            const double backY     = tipY - length * std::sin(angle);
            const double perpX     = -std::sin(angle);
            const double perpY     = std::cos(angle);

            wxGraphicsPath path = gc.CreatePath();
            path.MoveToPoint(tipX, tipY);
            path.AddLineToPoint(backX + halfWidth * perpX, backY + halfWidth * perpY);
            path.AddLineToPoint(backX - halfWidth * perpX, backY - halfWidth * perpY);
            path.CloseSubpath();
            gc.FillPath(path);
        }

        // Four-way arrow cross, used to represent "move / translate".
        wxBitmap MakeMoveIcon(const wxColour& colour)
        {
            wxBitmap bitmap(kIconSize, kIconSize, 32);
            bitmap.UseAlpha();

            wxMemoryDC dc(bitmap);
            dc.SetBackground(wxBrush(wxColour(0, 0, 0, 0)));
            dc.Clear();

            std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
            if (gc)
            {
                const double centre     = kIconSize / 2.0;
                const double tip        = kIconSize / 2.0 - 1.0;
                const double headLength = 7.0;
                const double headWidth  = 7.0;
                const double shaftStart = 3.5; // gap at the centre, arrows only

                gc->SetPen(wxPen(colour, 3));
                gc->SetBrush(wxBrush(colour));

                // Four independent shafts (not a single cross through the
                // centre) so the middle stays open and reads as a "move"
                // glyph rather than a plain plus sign.
                gc->StrokeLine(centre + shaftStart, centre, centre + tip - headLength, centre);
                gc->StrokeLine(centre - shaftStart, centre, centre - tip + headLength, centre);
                gc->StrokeLine(centre, centre + shaftStart, centre, centre + tip - headLength);
                gc->StrokeLine(centre, centre - shaftStart, centre, centre - tip + headLength);

                DrawArrowhead(*gc, centre + tip, centre, 0.0, headLength, headWidth);
                DrawArrowhead(*gc, centre - tip, centre, M_PI, headLength, headWidth);
                DrawArrowhead(*gc, centre, centre + tip, std::numbers::pi / 2.0, headLength,
                              headWidth);
                DrawArrowhead(*gc, centre, centre - tip, -std::numbers::pi / 2.0, headLength,
                              headWidth);
            }

            dc.SelectObject(wxNullBitmap);
            return bitmap;
        }

        // Circular arrow (three-quarter ring with an arrowhead), used to
        // represent "rotate".
        wxBitmap MakeRotateIcon(const wxColour& colour)
        {
            wxBitmap bitmap(kIconSize, kIconSize, 32);
            bitmap.UseAlpha();

            wxMemoryDC dc(bitmap);
            dc.SetBackground(wxBrush(wxColour(0, 0, 0, 0)));
            dc.Clear();

            std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
            if (gc)
            {
                const double centre = kIconSize / 2.0;
                const double radius = kIconSize / 2.0 - 5.0;

                // Leaves a clear quarter-circle gap so the shape reads as
                // an open arc, not a closed ring.
                constexpr double kStartAngle = -std::numbers::pi / 2.0;
                constexpr double kEndAngle   = std::numbers::pi / 2.0 * 3.0 - 0.55;

                gc->SetPen(wxPen(colour, 3));
                gc->SetBrush(wxBrush(colour));

                wxGraphicsPath path = gc->CreatePath();
                path.AddArc(centre, centre, radius, kStartAngle, kEndAngle, true);
                gc->StrokePath(path);

                const double tipAngle = kEndAngle + std::numbers::pi / 2.0; // tangent direction
                DrawArrowhead(*gc,
                              centre + radius * std::cos(kEndAngle),
                              centre + radius * std::sin(kEndAngle),
                              tipAngle,
                              8.0,
                              8.0);
            }

            dc.SelectObject(wxNullBitmap);
            return bitmap;
        }
    } // namespace

    TransformToolbar::TransformToolbar(wxWindow* parent)
        : wxPanel(parent, wxID_ANY)
    {
        auto* outerSizer = new wxBoxSizer(wxVERTICAL);
        SetSizer(outerSizer);

        auto* buttonsRow = new wxBoxSizer(wxHORIZONTAL);
        outerSizer->Add(buttonsRow, 0, wxEXPAND);

        const wxColour iconColour = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);

        move_button_ = MakeToggle(MakeMoveIcon(iconColour), tr("toolbar.transform.move"));
        buttonsRow->Add(move_button_, 0, wxALIGN_CENTER_VERTICAL | wxALL, 6);

        rotate_button_ = MakeToggle(MakeRotateIcon(iconColour), tr("toolbar.transform.rotate"));
        buttonsRow->Add(rotate_button_, 0, wxALIGN_CENTER_VERTICAL | wxALL, 6);

        cut_button_ = new wxToggleButton(this, wxID_ANY, tr("toolbar.transform.cut"), wxDefaultPosition,
                                         wxSize(kButtonSide, kButtonSide));
        buttonsRow->Add(cut_button_, 0, wxALIGN_CENTER_VERTICAL | wxALL, 6);

        // At the right end. Their clicks and enabled state go through the
        // frame (see HistoryEvents).
        buttonsRow->AddStretchSpacer();
        undo_button_ = MakeHistoryButton(ui::framework::wx::ids::history::kUndo, ui::icons::undoSvg,
                                         tr("toolbar.history.undo"), tr("toolbar.history.undo_tooltip"));
        buttonsRow->Add(undo_button_, 0, wxALIGN_CENTER_VERTICAL | wxALL, 6);
        redo_button_ = MakeHistoryButton(ui::framework::wx::ids::history::kRedo, ui::icons::redoSvg,
                                         tr("toolbar.history.redo"), tr("toolbar.history.redo_tooltip"));
        buttonsRow->Add(redo_button_, 0, wxALIGN_CENTER_VERTICAL | wxALL, 6);

        move_panel_ = MakeFieldsPanel("mm", -100000.0, 100000.0, 0.5, 2,
                                      move_target_combo_, move_x_, move_y_, move_z_);
        outerSizer->Add(move_panel_, 0, wxEXPAND);

        rotate_panel_ = MakeFieldsPanel("°", -360.0, 360.0, 1.0, 1,
                                        rotate_target_combo_, rotate_x_, rotate_y_, rotate_z_);
        outerSizer->Add(rotate_panel_, 0, wxEXPAND);

        cut_panel_            = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_SIMPLE);
        const auto addCutAxis = [this](wxSizer* sizer, const wxString& axis, wxSpinCtrlDouble*& control,
                                       double minimum, double maximum, double increment, int digits) {
            sizer->Add(new wxStaticText(cut_panel_, wxID_ANY, axis), 0,
                       wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
            control = new wxSpinCtrlDouble(cut_panel_, wxID_ANY, wxString::Format("%.*f", digits, 0.0),
                                           wxDefaultPosition, wxSize(90, 28), wxSP_ARROW_KEYS,
                                           minimum, maximum, 0.0, increment);
            control->SetDigits(static_cast<unsigned int>(digits));
            sizer->Add(control, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
        };
        auto* positionSizer = new wxBoxSizer(wxHORIZONTAL);
        positionSizer->Add(new wxStaticText(cut_panel_, wxID_ANY, tr("toolbar.transform.cut_position")), 0,
                           wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        addCutAxis(positionSizer, "X", cut_x_, -100000.0, 100000.0, 0.5, 2);
        addCutAxis(positionSizer, "Y", cut_y_, -100000.0, 100000.0, 0.5, 2);
        addCutAxis(positionSizer, "Z", cut_z_, -100000.0, 100000.0, 0.5, 2);

        auto* rotationSizer = new wxBoxSizer(wxHORIZONTAL);
        rotationSizer->Add(new wxStaticText(cut_panel_, wxID_ANY, tr("toolbar.transform.cut_rotation")), 0,
                           wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        addCutAxis(rotationSizer, "X", cut_rotate_x_, -360.0, 360.0, 1.0, 1);
        addCutAxis(rotationSizer, "Y", cut_rotate_y_, -360.0, 360.0, 1.0, 1);
        addCutAxis(rotationSizer, "Z", cut_rotate_z_, -360.0, 360.0, 1.0, 1);

        cut_keep_mode_ = new wxComboBox(cut_panel_, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                                        0, nullptr, wxCB_READONLY);
        cut_keep_mode_->Append(tr("toolbar.transform.cut_keep_negative"));
        cut_keep_mode_->Append(tr("toolbar.transform.cut_keep_positive"));
        cut_keep_mode_->Append(tr("toolbar.transform.cut_keep_both"));
        cut_keep_mode_->SetSelection(0);
        cut_apply_        = new wxButton(cut_panel_, wxID_ANY, tr("toolbar.transform.cut_apply"));
        auto* actionSizer = new wxBoxSizer(wxHORIZONTAL);
        actionSizer->Add(new wxStaticText(cut_panel_, wxID_ANY, tr("toolbar.transform.cut_keep")), 0,
                         wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        actionSizer->Add(cut_keep_mode_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
        actionSizer->Add(cut_apply_, 0, wxALIGN_CENTER_VERTICAL);
        auto* cutSizer = new wxBoxSizer(wxVERTICAL);
        cutSizer->Add(positionSizer, 0, wxALL, 8);
        cutSizer->Add(rotationSizer, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
        cutSizer->Add(actionSizer, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
        cut_panel_->SetSizer(cutSizer);
        outerSizer->Add(cut_panel_, 0, wxEXPAND);

        move_panel_->Hide();
        rotate_panel_->Hide();
        cut_panel_->Hide();

        move_target_combo_->Bind(wxEVT_COMBOBOX, [this](wxCommandEvent&) {
            OnTargetComboChanged(move_target_combo_);
        });
        rotate_target_combo_->Bind(wxEVT_COMBOBOX, [this](wxCommandEvent&) {
            OnTargetComboChanged(rotate_target_combo_);
        });

        // The two panels are mutually exclusive so "the active tool" is
        // always well-defined for the gizmo.
        move_button_->Bind(wxEVT_TOGGLEBUTTON, [this](wxCommandEvent&) {
            if (move_button_->GetValue())
            {
                rotate_button_->SetValue(false);
                cut_button_->SetValue(false);
                ShowFieldsPanel(move_panel_);
            }
            else
                HideFieldsPanels();
            NotifyActiveToolChanged();
        });

        rotate_button_->Bind(wxEVT_TOGGLEBUTTON, [this](wxCommandEvent&) {
            if (rotate_button_->GetValue())
            {
                move_button_->SetValue(false);
                cut_button_->SetValue(false);
                ShowFieldsPanel(rotate_panel_);
            }
            else
                HideFieldsPanels();
            NotifyActiveToolChanged();
        });

        cut_button_->Bind(wxEVT_TOGGLEBUTTON, [this](wxCommandEvent&) {
            if (cut_button_->GetValue())
            {
                move_button_->SetValue(false);
                rotate_button_->SetValue(false);
                ShowFieldsPanel(cut_panel_);
            }
            else
                HideFieldsPanels();
            NotifyActiveToolChanged();
        });

        const auto cutPlaneChanged = [this](wxCommandEvent&) {
            if (on_cut_plane_changed_)
                on_cut_plane_changed_(GetCutPlaneValues());
        };
        for (wxSpinCtrlDouble* control : {cut_x_, cut_y_, cut_z_, cut_rotate_x_, cut_rotate_y_, cut_rotate_z_})
        {
            control->Bind(wxEVT_SPINCTRLDOUBLE, cutPlaneChanged);
            control->Bind(wxEVT_TEXT, cutPlaneChanged);
        }
        cut_keep_mode_->Bind(wxEVT_COMBOBOX, cutPlaneChanged);
        cut_apply_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (on_cut_requested_)
                on_cut_requested_(GetCutPlaneValues());
        });

        SetEnabled(false);
    }

    void TransformToolbar::SetEnabled(bool enabled)
    {
        if (!enabled)
        {
            move_button_->SetValue(false);
            rotate_button_->SetValue(false);
            cut_button_->SetValue(false);
            HideFieldsPanels();
        }

        move_button_->Enable(enabled);
        rotate_button_->Enable(enabled);
        cut_button_->Enable(enabled);
        move_target_combo_->Enable(enabled);
        rotate_target_combo_->Enable(enabled);
        for (wxSpinCtrlDouble* control : {cut_x_, cut_y_, cut_z_, cut_rotate_x_, cut_rotate_y_, cut_rotate_z_})
            control->Enable(enabled);
        cut_keep_mode_->Enable(enabled);
        cut_apply_->Enable(enabled);
        NotifyActiveToolChanged();
    }

    void TransformToolbar::ResetValues()
    {
        move_x_->SetValue(0.0);
        move_y_->SetValue(0.0);
        move_z_->SetValue(0.0);
        rotate_x_->SetValue(0.0);
        rotate_y_->SetValue(0.0);
        rotate_z_->SetValue(0.0);
    }

    void TransformToolbar::SetTargets(const wxArrayString& modelNames)
    {
        const int      previousTarget = GetTargetIndex();
        const wxString previous       = move_target_combo_->GetStringSelection();
        model_names_                  = modelNames;

        int target = -1;
        if (previousTarget == -2)
            target = -2;
        else if (const int found = model_names_.Index(previous); previousTarget >= 0 && found != wxNOT_FOUND)
            target = found;
        FillTargets(target);
    }

    void TransformToolbar::SetSelectionCount(std::size_t count)
    {
        selection_count_ = count;
        FillTargets(GetTargetIndex());
    }

    void TransformToolbar::FillTargets(int target)
    {
        const bool hasSelectionEntry = selection_count_ >= 2;
        for (wxComboBox* combo : {move_target_combo_, rotate_target_combo_})
        {
            combo->Clear();
            combo->Append(tr("toolbar.transform.all_models"));
            combo->Append(model_names_);
            if (hasSelectionEntry)
                combo->Append(tr("toolbar.transform.selected", {{"count", wxString::Format("%zu", selection_count_)}}));
        }
        SetTargetIndex(target);
    }

    int TransformToolbar::GetTargetIndex() const
    {
        const int selection = move_target_combo_->GetSelection();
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
        move_target_combo_->SetSelection(entry);
        rotate_target_combo_->SetSelection(entry);
    }

    void TransformToolbar::CloseActiveTool()
    {
        move_button_->SetValue(false);
        rotate_button_->SetValue(false);
        cut_button_->SetValue(false);
        HideFieldsPanels();
        NotifyActiveToolChanged();
    }

    void TransformToolbar::SetOnTargetChanged(std::function<void(int)> callback)
    {
        on_target_changed_ = std::move(callback);
    }

    TransformToolbar::ActiveTool TransformToolbar::GetActiveTool() const
    {
        if (move_button_->GetValue())
            return ActiveTool::Move;
        if (rotate_button_->GetValue())
            return ActiveTool::Rotate;
        if (cut_button_->GetValue())
            return ActiveTool::Cut;
        return ActiveTool::None;
    }

    void TransformToolbar::OpenTool(ActiveTool tool)
    {
        if (tool == ActiveTool::None)
        {
            CloseActiveTool();
            return;
        }
        if (!move_button_->IsEnabled())
            return;
        move_button_->SetValue(tool == ActiveTool::Move);
        rotate_button_->SetValue(tool == ActiveTool::Rotate);
        cut_button_->SetValue(tool == ActiveTool::Cut);
        ShowFieldsPanel(tool == ActiveTool::Move     ? move_panel_
                        : tool == ActiveTool::Rotate ? rotate_panel_
                                                     : cut_panel_);
        NotifyActiveToolChanged();
    }

    void TransformToolbar::SetOnActiveToolChanged(std::function<void(ActiveTool)> callback)
    {
        on_active_tool_changed_ = std::move(callback);
    }

    TransformToolbar::PlaneCutValues TransformToolbar::GetCutPlaneValues() const
    {
        return {cut_x_->GetValue(), cut_y_->GetValue(), cut_z_->GetValue(),
                cut_rotate_x_->GetValue(), cut_rotate_y_->GetValue(), cut_rotate_z_->GetValue(),
                std::max(0, cut_keep_mode_->GetSelection())};
    }

    void TransformToolbar::SetOnCutRequested(std::function<void(const PlaneCutValues&)> callback)
    {
        on_cut_requested_ = std::move(callback);
    }

    void TransformToolbar::SetOnCutPlaneChanged(std::function<void(const PlaneCutValues&)> callback)
    {
        on_cut_plane_changed_ = std::move(callback);
    }

    void TransformToolbar::SetCutPlanePosition(double x, double y, double z)
    {
        cut_x_->SetValue(x);
        cut_y_->SetValue(y);
        cut_z_->SetValue(z);
        if (on_cut_plane_changed_)
            on_cut_plane_changed_(GetCutPlaneValues());
    }

    void TransformToolbar::NotifyActiveToolChanged()
    {
        if (on_active_tool_changed_)
            on_active_tool_changed_(GetActiveTool());
    }

    void TransformToolbar::OnTargetComboChanged(wxComboBox* source)
    {
        wxComboBox* other = source == move_target_combo_ ? rotate_target_combo_ : move_target_combo_;
        other->SetSelection(source->GetSelection());

        if (on_target_changed_)
            on_target_changed_(GetTargetIndex());
    }

    wxToggleButton* TransformToolbar::MakeToggle(const wxBitmap& icon, const wxString& label)
    {
        auto* button = new wxToggleButton(this, wxID_ANY, label, wxDefaultPosition,
                                          wxSize(kButtonSide, kButtonSide));
        button->SetBitmap(icon, wxTOP);
        return button;
    }

    wxToggleButton* TransformToolbar::MakeHistoryButton(int id, const char* iconSvg, const wxString& label, const wxString& tooltip)
    {
        // A toggle button only to look like Move and Rotate: it pops back up
        // at once, and its click goes on to the frame.
        auto* button = new wxToggleButton(this, id, label, wxDefaultPosition, wxSize(kButtonSide, kButtonSide));
        button->SetBitmap(ui::icons::MakeIcon(iconSvg, kIconSize), wxTOP);
        button->SetToolTip(tooltip);
        button->Bind(wxEVT_TOGGLEBUTTON, [button](wxCommandEvent& event) {
            button->SetValue(false);
            event.Skip();
        });
        button->Disable(); // until there is something to undo or redo
        return button;
    }

    wxPanel* TransformToolbar::MakeFieldsPanel(const wxString&    unit,
                                               double             min_range,
                                               double             max_range,
                                               double             increment,
                                               int                digits,
                                               wxComboBox*&       outTarget,
                                               wxSpinCtrlDouble*& outX,
                                               wxSpinCtrlDouble*& outY,
                                               wxSpinCtrlDouble*& outZ)
    {
        auto* panel = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                  wxBORDER_SIMPLE);

        outTarget = new wxComboBox(panel, wxID_ANY, tr("toolbar.transform.all_models"), wxDefaultPosition,
                                   wxSize(160, -1), 0, nullptr, wxCB_READONLY);
        outTarget->Append(tr("toolbar.transform.all_models"));
        outTarget->SetSelection(0);

        auto*        fieldsSizer = new wxBoxSizer(wxHORIZONTAL);
        const wxSize spinSize(80, 28);

        const auto addAxis = [&](const wxString& axisLabel, wxSpinCtrlDouble*& out) {
            fieldsSizer->Add(new wxStaticText(panel, wxID_ANY, axisLabel), 0,
                             wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);

            out = new wxSpinCtrlDouble(panel, wxID_ANY, wxString::Format("%.*f", digits, 0.0),
                                       wxDefaultPosition, spinSize, wxSP_ARROW_KEYS,
                                       min_range, max_range, 0.0, increment);
            out->SetDigits(static_cast<unsigned int>(digits));
            fieldsSizer->Add(out, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
        };

        addAxis("X", outX);
        addAxis("Y", outY);
        addAxis("Z", outZ);

        fieldsSizer->Add(new wxStaticText(panel, wxID_ANY, unit), 0, wxALIGN_CENTER_VERTICAL);

        auto* outerSizer = new wxBoxSizer(wxVERTICAL);
        outerSizer->Add(outTarget, 0, ui::framework::wx::combineFlags(wxLEFT, wxRIGHT, wxTOP, wxEXPAND), 10);
        outerSizer->Add(fieldsSizer, 0, wxALL, 10);
        panel->SetSizer(outerSizer);

        return panel;
    }

    void TransformToolbar::ShowFieldsPanel(wxPanel* panel)
    {
        move_panel_->Show(panel == move_panel_);
        rotate_panel_->Show(panel == rotate_panel_);
        cut_panel_->Show(panel == cut_panel_);
        Layout();
        if (GetParent() != nullptr)
            GetParent()->Layout();
    }

    void TransformToolbar::HideFieldsPanels()
    {
        move_panel_->Hide();
        rotate_panel_->Hide();
        cut_panel_->Hide();
        Layout();
        if (GetParent() != nullptr)
            GetParent()->Layout();
    }

} // namespace ui::toolbars
