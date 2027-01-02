#include "section_panel.hpp"

#include "platform/settings/settings_registry.hpp"
#include "ui/framework/wx/flags/flags.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"
#include "ui/panels/page_controls.hpp"
#include "ui/widgets/stage_bar/stage_bar.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <numeric>
#include <utility>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/listbox.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/tglbtn.h>
#include <wx/wrapsizer.h>

using application::service::CutPlacement;
using application::service::ForceDirection;
using application::service::LoadTool;
using application::service::SplitStage;
using application::tasks::SectionLayout;
using application::tasks::SectionOptions;
using application::tasks::SectionReport;
using application::tasks::StrainReport;
using platform::settings::SettingsRegistry;
using ui::framework::wx::combineFlags;
using ui::framework::wx::locale::tr;
using ui::framework::wx::theme::Role;
using ui::framework::wx::theme::ThemeManager;

namespace ui::panels
{
    namespace
    {
        constexpr int         kGap      = kPageGap;
        constexpr double      kFarthest = 1'000'000.0; // where a model can be, mm
        constexpr const char* kNoJoint  = "none";
        constexpr double      kSafest   = 100.0; // times: beyond, how many no longer matters

        // As CutPlacement numbers them.
        constexpr std::array<const char*, 3> kAxes{"x", "y", "z"};

        // "Tilt around Y", for a plane across an axis: the next one, or the one after.
        wxString tiltName(std::size_t axis, std::size_t which)
        {
            constexpr std::array<const char*, 3> kNames{"X", "Y", "Z"};
            return tr("section.cut.tilt", {{"axis", kNames[(axis + 1 + which) % kNames.size()]}});
        }

        // Which way a force goes, seen from the front: an arrow, or its tip (a dot) or its tail (a cross).
        wxString arrowOf(const application::service::Vec3& direction)
        {
            constexpr double kNone = 0.38; // of its length: less, it hardly goes that way
            const auto       place = [](double along) -> std::size_t {
                if (along < -kNone)
                    return 0;
                return along > kNone ? 2 : 1;
            };
            const std::array<const char*, 9> arrows{"\u2199", "\u2193", "\u2198", "\u2190", direction.y < 0.0 ? "\u2299" : "\u2297", "\u2192", "\u2196", "\u2191", "\u2197"};
            return wxString::FromUTF8(arrows.at(place(direction.z) * 3 + place(direction.x)));
        }

        wxString percentOf(double strain)
        {
            const double percent = strain * 100.0;
            return wxString::Format(percent < 10.0 ? "%.1f" : "%.0f", percent);
        }

        // How strained a model is, at worst: 1 is all that is safe.
        wxString strainOf(const std::string& name, double worst)
        {
            return tr(worst > 1.0 ? "section.loads.too_strained" : "section.loads.strained", {{"name", wxString::FromUTF8(name)}, {"percent", percentOf(worst)}});
        }

        // The same for its joints.
        wxString jointStrainOf(const application::tasks::StrainedJoint& worst)
        {
            return tr(worst.joint.strain > 1.0 ? "section.loads.joint_too_strained" : "section.loads.joint_strained",
                      {{"below", wxString::FromUTF8(worst.below)}, {"above", wxString::FromUTF8(worst.above)}, {"percent", percentOf(worst.joint.strain)}});
        }
    } // namespace

    SectionPanel::SectionPanel(wxWindow* parent, application::service::ChosenPrinter printer, Actions actions)
        : wxScrolledWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL)
        , printer_(std::move(printer))
        , actions_(std::move(actions))
        , joints_(application::tasks::jointTypeIds())
    {
        SetMinSize(wxSize(kPageWidth, -1));
        SetScrollRate(0, 10);
        joints_.emplace_back(); // flat cuts

        auto* layout = new wxBoxSizer(wxVERTICAL);
        ThemeManager::setRole(addText(this, layout, tr("section.title")), Role::Heading);
        ThemeManager::setRole(addText(this, layout, tr("section.note"), kGap / 2), Role::Muted);
        printerText_ = addText(this, layout, "");
        addJointControls(layout);
        addLoadControls(layout);
        addCutControls(layout);
        addButtons(layout);
        bar_ = new ui::widgets::StageBar(this, {0.5, 0.65, 1.0}); // as sectionMesh() tells it: cutting, joining, finishing
        layout->Add(bar_, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT, wxBOTTOM), kGap);
        doing_ = addText(this, layout, "", 0);
        bar_->Hide();
        doing_->Hide();
        following_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { followSplit(); });
        result_ = addText(this, layout, "", 0);
        layout->AddSpacer(kGap);
        SetSizer(layout);

        // Clicks go back to selecting models once the page is out of sight, and the cutting plane goes with it.
        Bind(wxEVT_SHOW, &SectionPanel::onPageShown, this);

        restore();
        RefreshLoads();
        SetTargetCount(0);
        showText();
    }

    void SectionPanel::addJointControls(wxSizer* page)
    {
        const auto [box, layout] = addGroup(this, page, tr("section.joint"));
        layout->AddSpacer(kGap / 2);
        wxArrayString names;
        for (const auto& id : joints_)
            names.Add(tr("section.joint_type." + (id.empty() ? std::string(kNoJoint) : id)));
        joint_ = new wxChoice(box, wxID_ANY, wxDefaultPosition, wxSize(1, -1), names);
        joint_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { save(); });
        layout->Add(joint_, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kGap);

        addText(box, layout, tr("section.clearance"));
        clearance_ = makeField(box, 0.0, 2.0, 0.05, SectionOptions().clearance);
        clearance_->SetToolTip(tr("section.clearance_tooltip"));
        clearance_->Bind(wxEVT_SPINCTRLDOUBLE, [this](wxSpinDoubleEvent&) { save(); });
        layout->Add(clearance_, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kGap);

        orient_ = new wxCheckBox(box, wxID_ANY, tr("section.orient"));
        orient_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { save(); });
        layout->Add(orient_, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);

        assembled_ = new wxCheckBox(box, wxID_ANY, tr("section.assembled"));
        assembled_->SetToolTip(tr("section.assembled_tooltip"));
        assembled_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { save(); });
        layout->Add(assembled_, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);
        layout->AddSpacer(kGap);
    }

    void SectionPanel::addLoadControls(wxSizer* page)
    {
        const auto [box, layout] = addGroup(this, page, tr("section.loads.title"));
        ThemeManager::setRole(addText(box, layout, tr("section.loads.note"), kGap / 2), Role::Muted);

        layout->AddSpacer(kGap / 2);
        auto* grid = new wxFlexGridSizer(2, kGap / 2, kGap);
        grid->AddGrowableCol(1);
        grid->Add(new wxStaticText(box, wxID_ANY, tr("section.loads.direction")), 0, wxALIGN_CENTER_VERTICAL);
        direction_ = new wxChoice(box, wxID_ANY, wxDefaultPosition, wxSize(1, -1), forceDirectionNames());
        direction_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
            save();
            placeLoads();
        });
        grid->Add(direction_, 0, wxEXPAND);
        grid->Add(new wxStaticText(box, wxID_ANY, tr("section.loads.newtons")), 0, wxALIGN_CENTER_VERTICAL);
        newtons_ = makeField(box, kWeakestForce, kStrongestForce, 5.0, 10.0);
        newtons_->SetDigits(1);
        newtons_->SetToolTip(tr("section.loads.newtons_tooltip"));
        newtons_->Bind(wxEVT_SPINCTRLDOUBLE, [this](wxSpinDoubleEvent&) { onNewtonsEdited(); });
        grid->Add(newtons_, 0, wxEXPAND);
        layout->Add(grid, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kGap);

        addLoadList(box, layout);

        weight_ = new wxCheckBox(box, wxID_ANY, tr("section.loads.weight"));
        weight_->SetToolTip(tr("section.loads.weight_tooltip"));
        weight_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
            save();
            if (strain_->GetValue())
                showStrain();
        });
        layout->Add(weight_, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);

        strain_ = new wxCheckBox(box, wxID_ANY, tr("section.loads.show_strain"));
        strain_->SetToolTip(tr("section.loads.show_strain_tooltip"));
        strain_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { showStrain(); });
        layout->Add(strain_, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);
        strainText_ = addText(box, layout, "", kGap / 2);
        layout->AddSpacer(kGap);
    }

    void SectionPanel::addLoadList(wxWindow* box, wxSizer* layout)
    {
        auto*      tools   = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
        const auto addTool = [&](const char* label, const char* tooltip, LoadTool tool) {
            auto* button = new wxToggleButton(box, wxID_ANY, tr(label), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
            button->SetToolTip(tr(tooltip));
            button->Bind(wxEVT_TOGGLEBUTTON, [this, tool](wxCommandEvent& event) { pickLoadTool(event.IsChecked() ? tool : LoadTool::None); });
            tools->Add(button, 0, combineFlags(wxRIGHT, wxBOTTOM), kGap / 2);
            return button;
        };
        force_ = addTool("section.loads.add_force", "section.loads.add_force_tooltip", LoadTool::Force);
        hold_  = addTool("section.loads.add_hold", "section.loads.add_hold_tooltip", LoadTool::Hold);
        layout->Add(tools, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT, wxTOP), kGap);

        loads_ = new wxListBox(box, wxID_ANY, wxDefaultPosition, wxSize(1, FromDIP(70)));
        loads_->SetToolTip(tr("section.loads.list_tooltip"));
        loads_->Bind(wxEVT_LISTBOX, [this](wxCommandEvent&) { onLoadPicked(); });
        loads_->Bind(wxEVT_LISTBOX_DCLICK, [this](wxCommandEvent&) { onLoadDoubleClicked(); });
        layout->Add(loads_, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kGap);
        moveText_ = new wxStaticText(box, wxID_ANY, "");
        moveText_->Hide();
        layout->Add(moveText_, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);
        remove_ = new wxButton(box, wxID_ANY, tr("section.loads.remove"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        remove_->Disable();
        remove_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (const LoadRow* picked = pickedLoad(); picked != nullptr && actions_.removeLoad)
                actions_.removeLoad(LoadRow(*picked)); // a copy: the list is filled again meanwhile
        });
        layout->Add(remove_, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);
    }

    void SectionPanel::addCutControls(wxSizer* page)
    {
        const auto [box, layout] = addGroup(this, page, tr("section.cut.title"));
        ThemeManager::setRole(addText(box, layout, tr("section.cut.note"), kGap / 2), Role::Muted);
        plane_ = new wxCheckBox(box, wxID_ANY, tr("section.cut.show"));
        plane_->SetToolTip(tr("section.cut.show_tooltip"));
        plane_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { onPlaneShown(); });
        layout->Add(plane_, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);

        layout->AddSpacer(kGap);
        auto* grid = new wxFlexGridSizer(2, kGap / 2, kGap);
        grid->AddGrowableCol(1);
        const auto addRow = [&](wxWindow* field, const wxString& label) {
            auto* name = new wxStaticText(box, wxID_ANY, label);
            name->MoveBeforeInTabOrder(field);
            grid->Add(name, 0, wxALIGN_CENTER_VERTICAL);
            grid->Add(field, 0, wxEXPAND);
            return name;
        };
        wxArrayString axes;
        for (const char* axis : kAxes)
            axes.Add(tr(std::string("section.cut.axes.") + axis));
        across_ = new wxChoice(box, wxID_ANY, wxDefaultPosition, wxSize(1, -1), axes);
        across_->SetSelection(0);
        across_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { onAxisPicked(); });
        addRow(across_, tr("section.cut.across"));
        position_ = makeField(box, -kFarthest, kFarthest, 1.0, 0.0);
        position_->Bind(wxEVT_SPINCTRLDOUBLE, [this](wxSpinDoubleEvent&) { onPlaneEdited(); });
        addRow(position_, tr("section.cut.position"));
        for (std::size_t i = 0; i < tilts_.size(); ++i)
        {
            tilts_[i] = makeField(box, -CutPlacement::kMostTilt, CutPlacement::kMostTilt, 5.0, 0.0);
            tilts_[i]->SetDigits(1);
            tilts_[i]->Bind(wxEVT_SPINCTRLDOUBLE, [this](wxSpinDoubleEvent&) { onPlaneEdited(); });
            tiltNames_[i] = addRow(tilts_[i], tiltName(0, i));
        }
        layout->Add(grid, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kGap);

        cut_ = new wxButton(box, wxID_ANY, tr("section.cut.cut"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        cut_->SetToolTip(tr("section.cut.cut_tooltip"));
        cut_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { cut(); });
        layout->Add(cut_, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);
        cutText_ = addText(box, layout, "", kGap / 2);
        layout->AddSpacer(kGap);
    }

    void SectionPanel::addButtons(wxSizer* layout)
    {
        // Wraps: a long translation goes to the next line instead of widening the dock.
        auto* buttons = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
        split_        = new wxButton(this, wxID_ANY, tr("section.split"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        split_->SetToolTip(tr("section.split_tooltip"));
        ThemeManager::setRole(split_, Role::Primary);
        split_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { split(); });
        buttons->Add(split_, 0, combineFlags(wxRIGHT, wxBOTTOM), kGap / 2);

        export_ = new wxButton(this, wxID_ANY, tr("section.export_parts"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        export_->SetToolTip(tr("section.export_parts_tooltip"));
        export_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (actions_.exportParts)
                actions_.exportParts();
        });
        buttons->Add(export_, 0, combineFlags(wxRIGHT, wxBOTTOM), kGap / 2);

        guide_ = new wxButton(this, wxID_ANY, tr("section.guide"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        guide_->SetToolTip(tr("section.guide_tooltip"));
        guide_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (actions_.saveGuide)
                actions_.saveGuide(history_.plans(models_));
        });
        buttons->Add(guide_, 0, combineFlags(wxRIGHT, wxBOTTOM), kGap / 2);

        play_ = new wxButton(this, wxID_ANY, tr("section.assemble"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        play_->SetToolTip(tr("section.assemble_tooltip"));
        play_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (actions_.playAssembly && !actions_.playAssembly(history_))
                showNoneFits();
        });
        buttons->Add(play_, 0, combineFlags(wxRIGHT, wxBOTTOM), kGap / 2);

        whole_ = new wxToggleButton(this, wxID_ANY, tr("section.view_assembled"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        whole_->SetToolTip(tr("section.view_assembled_tooltip"));
        whole_->Bind(wxEVT_TOGGLEBUTTON, [this](wxCommandEvent& event) {
            if (!actions_.viewAssembled || actions_.viewAssembled(event.IsChecked(), history_))
                return;
            whole_->SetValue(false);
            showNoneFits();
        });
        buttons->Add(whole_, 0, combineFlags(wxRIGHT, wxBOTTOM), kGap / 2);
        enableGuide();
        layout->Add(buttons, 0, combineFlags(wxEXPAND, wxALL), kGap);
    }

    void SectionPanel::showNoneFits()
    {
        result_->SetLabelText(tr("section.assemble_none")); // until the next split
        result_->Wrap(FromDIP(kPageTextWidth));
        FitInside();
        Layout();
    }

    void SectionPanel::ShowAssembled(bool isShown)
    {
        whole_->SetValue(isShown);
    }

    SectionPanel::~SectionPanel()
    {
        Unbind(wxEVT_SHOW, &SectionPanel::onPageShown, this); // Windows hides the page while deleting it
    }

    void SectionPanel::onPageShown(wxShowEvent& event)
    {
        if (event.IsShown())
            refreshPlane();
        else
        {
            pickLoadTool(LoadTool::None);
            hidePlane();
        }
        event.Skip();
    }

    void SectionPanel::restore()
    {
        const auto& settings = SettingsRegistry::getInstance();
        const auto  isSet    = [&](const char* key, bool fallback) {
            const std::string value = settings.get(key);
            return value.empty() ? fallback : value == "1";
        };

        showPrinter();

        const std::string joint  = settings.get(kSectionJointSetting);
        const auto        chosen = std::ranges::find(joints_, joint == kNoJoint ? std::string() : joint);
        joint_->SetSelection(joint.empty() || chosen == joints_.end() ? 0 : static_cast<int>(chosen - joints_.begin()));

        if (double clearance = 0.0; wxString::FromUTF8(settings.get(kSectionClearanceSetting)).ToCDouble(&clearance))
            clearance_->SetValue(clearance);
        orient_->SetValue(isSet(kSectionOrientSetting, true));
        assembled_->SetValue(isSet(kSectionAssembledSetting, false));

        long direction = 0;
        if (!wxString::FromUTF8(settings.get(kSectionDirectionSetting)).ToLong(&direction) || direction < 0 || std::cmp_greater_equal(direction, application::service::kForceDirections.size()))
            direction = 0;
        direction_->SetSelection(static_cast<int>(direction));
        if (double newtons = 0.0; wxString::FromUTF8(settings.get(kSectionNewtonsSetting)).ToCDouble(&newtons))
            newtons_->SetValue(std::clamp(newtons, kWeakestForce, kStrongestForce));
        weight_->SetValue(isSet(kSectionWeightSetting, false));
    }

    void SectionPanel::save() const
    {
        auto&       settings = SettingsRegistry::getInstance();
        const auto& joint    = joints_[static_cast<std::size_t>(joint_->GetSelection())];
        settings.set(kSectionJointSetting, joint.empty() ? kNoJoint : joint);
        settings.set(kSectionClearanceSetting, toSavedText(clearance_->GetValue()).utf8_string());
        settings.set(kSectionOrientSetting, orient_->GetValue() ? "1" : "0");
        settings.set(kSectionAssembledSetting, assembled_->GetValue() ? "1" : "0");
        settings.set(kSectionDirectionSetting, std::to_string(direction_->GetSelection()));
        settings.set(kSectionNewtonsSetting, toSavedText(newtons_->GetValue()).utf8_string());
        settings.set(kSectionWeightSetting, weight_->GetValue() ? "1" : "0");
    }

    void SectionPanel::UsePrinter(application::service::ChosenPrinter printer)
    {
        printer_ = std::move(printer);
        if (printer_.known)
            clearance_->SetValue(application::service::defaultClearance(printer_.known->technology));
        save();
        showPrinter();
        FitInside();
        Layout();
    }

    void SectionPanel::showPrinter()
    {
        printerText_->SetLabelText(describePrinter(printer_));
        printerText_->Wrap(FromDIP(kPageTextWidth));
    }

    SectionOptions SectionPanel::GetOptions() const
    {
        SectionOptions options;
        options.volume       = printer_.volume;
        options.joint        = joints_[static_cast<std::size_t>(joint_->GetSelection())];
        options.clearance    = clearance_->GetValue();
        options.orient       = orient_->GetValue();
        options.layout       = assembled_->GetValue() ? SectionLayout::Assembled : SectionLayout::Plates;
        options.loads.weight = weight_->GetValue(); // forces are the models' own
        return options;
    }

    void SectionPanel::SetTargetCount(std::size_t models)
    {
        split_->Enable(models > 0);
        export_->Enable(models > 0);
        refreshPlane();
    }

    void SectionPanel::onPlaneShown()
    {
        cutText_->SetLabelText("");
        if (!plane_->GetValue())
            hidePlane();
        refreshPlane();
    }

    void SectionPanel::hidePlane()
    {
        if (actions_.showPlane)
            actions_.showPlane(nullptr, {});
    }

    void SectionPanel::onAxisPicked()
    {
        if (targets_)
            placement_ = CutPlacement::across(*targets_, static_cast<std::size_t>(across_->GetSelection()));
        refreshPlane();
    }

    void SectionPanel::onPlaneEdited()
    {
        if (placement_ && targets_)
        {
            placement_->tilts     = {tilts_[0]->GetValue(), tilts_[1]->GetValue()};
            const auto [from, to] = placement_->range(*targets_);
            placement_->position  = std::clamp(position_->GetValue(), from, to);
        }
        refreshPlane();
    }

    void SectionPanel::MovePlane(const application::service::Vec3& through)
    {
        if (!plane_->GetValue() || !placement_ || !targets_)
            return;
        placement_->moveTo(through, *targets_);
        refreshPlane();
    }

    void SectionPanel::refreshPlane()
    {
        targets_         = actions_.targetBounds ? actions_.targetBounds() : std::nullopt;
        const bool shown = plane_->GetValue();
        if (shown && targets_)
        {
            if (!placement_)
                placement_ = CutPlacement::across(*targets_);
            else if (const auto [from, to] = placement_->range(*targets_); placement_->position < from || placement_->position > to)
                placement_->position = targets_->center()[placement_->axis]; // other models, elsewhere
            across_->SetSelection(static_cast<int>(placement_->axis));
            if (position_->GetValue() != placement_->position)
                position_->SetValue(placement_->position);
            for (std::size_t i = 0; i < tilts_.size(); ++i)
            {
                if (tilts_[i]->GetValue() != placement_->tilts[i])
                    tilts_[i]->SetValue(placement_->tilts[i]);
                if (const wxString name = tiltName(placement_->axis, i); tiltNames_[i]->GetLabelText() != name)
                    tiltNames_[i]->SetLabelText(name);
            }
        }
        const bool usable = shown && targets_.has_value();
        plane_->Enable(targets_.has_value());
        for (wxWindow* control : std::initializer_list<wxWindow*>{across_, position_, tilts_[0], tilts_[1], cut_})
            control->Enable(usable);
        if (shown && IsShown() && actions_.showPlane)
            actions_.showPlane(usable ? &*placement_ : nullptr, targets_.value_or(application::service::Box3()));
    }

    void SectionPanel::cut()
    {
        if (!actions_.cut || !placement_ || !targets_)
            return;
        startOver();
        SectionOptions options = GetOptions();
        options.layout         = SectionLayout::Assembled; // laying them on plates is for the last cut: Split does it
        options.plane          = placement_->plane(*targets_);
        const auto started     = static_cast<std::ptrdiff_t>(actions_.cut(options));
        running_ += started;
        cutText_->SetLabelText(started == 0 ? tr("section.cut.misses") : wxString());
        cutText_->Wrap(FromDIP(kPageTextWidth));
        if (started > 0) // else it would be in the way of what it gives
        {
            plane_->SetValue(false);
            onPlaneShown();
        }
        enableGuide();
        showText();
    }

    LoadTool SectionPanel::loadTool() const
    {
        if (force_->GetValue())
            return LoadTool::Force;
        return hold_->GetValue() ? LoadTool::Hold : LoadTool::None;
    }

    void SectionPanel::pickLoadTool(LoadTool tool)
    {
        EndMove();
        force_->SetValue(tool == LoadTool::Force);
        hold_->SetValue(tool == LoadTool::Hold);
        if (tool != LoadTool::None) // the strength is the next force's, not one's of the list
            loads_->SetSelection(wxNOT_FOUND);
        remove_->Enable(pickedLoad() != nullptr);
        placeLoads();
    }

    void SectionPanel::placeLoads()
    {
        if (actions_.placeLoads)
            actions_.placeLoads(loadTool(), static_cast<ForceDirection>(direction_->GetSelection()), newtons_->GetValue());
    }

    const SectionPanel::LoadRow* SectionPanel::pickedLoad() const
    {
        const int row = loads_->GetSelection();
        return row >= 0 && static_cast<std::size_t>(row) < rows_.size() ? &rows_[static_cast<std::size_t>(row)] : nullptr;
    }

    void SectionPanel::onLoadPicked()
    {
        const LoadRow* picked = pickedLoad();
        if (picked != nullptr)
        {
            pickLoadTool(LoadTool::None);
            if (picked->isForce)
                newtons_->SetValue(picked->newtons);
        }
        remove_->Enable(picked != nullptr);
    }

    void SectionPanel::onLoadDoubleClicked()
    {
        const LoadRow* picked = pickedLoad();
        if (picked == nullptr)
            return;
        const LoadRow row = *picked; // a copy: the list is filled again meanwhile
        if (!row.isForce)
        {
            startMove(row); // where it is: all there is to change
            return;
        }
        std::optional<ForceEdit> edit;
        if (ask_force_)
            edit = ask_force_(row);
        else if (ForceDialog dialog(this, row); dialog.ShowModal() == wxID_OK)
            edit = dialog.GetEdit();
        if (!edit)
            return;
        if (actions_.editLoad)
            actions_.editLoad(row, edit->way, edit->newtons);
        if (pickedLoad() != nullptr)
            newtons_->SetValue(edit->newtons);
        if (edit->isMoved)
            startMove(row);
    }

    void SectionPanel::startMove(const LoadRow& row)
    {
        if (!actions_.moveLoad)
            return;
        pickLoadTool(LoadTool::None);
        actions_.moveLoad(&row);
        moveText_->SetLabelText(tr("section.loads.moving", {{"name", wxString::FromUTF8(row.name)}}));
        moveText_->Wrap(FromDIP(kPageTextWidth));
        moveText_->Show();
        FitInside();
        Layout();
    }

    bool SectionPanel::EndMove()
    {
        if (!moveText_->IsShown())
            return false;
        moveText_->Hide();
        actions_.moveLoad(nullptr);
        FitInside();
        Layout();
        return true;
    }

    void SectionPanel::SetAskForce(std::function<std::optional<ForceEdit>(const LoadRow&)> ask)
    {
        ask_force_ = std::move(ask);
    }

    void SectionPanel::onNewtonsEdited()
    {
        save();
        if (const LoadRow* picked = pickedLoad(); picked != nullptr && picked->isForce && actions_.setNewtons)
            actions_.setNewtons(LoadRow(*picked), newtons_->GetValue());
        placeLoads();
    }

    void SectionPanel::RefreshLoads()
    {
        EndMove(); // it was put there, or may be gone
        const int kept = loads_->GetSelection();
        auto      rows = actions_.loads ? actions_.loads() : std::vector<LoadRow>();
        if (rows == rows_ && std::cmp_equal(loads_->GetCount(), rows.size()))
            return;
        const bool sameCount  = rows.size() == rows_.size();
        rows_                 = std::move(rows);
        const bool    several = std::ranges::any_of(rows_, [&](const LoadRow& row) { return row.model != rows_.front().model; });
        wxArrayString shown;
        for (const auto& row : rows_)
        {
            const wxString text = row.isForce ? arrowOf(row.direction) + " " + wxString::Format("%.1f N", row.newtons) : tr("section.loads.hold");
            shown.Add(several ? text + " (" + wxString::FromUTF8(row.name) + ")" : text);
        }
        loads_->Set(shown);
        if (sameCount && kept != wxNOT_FOUND) // one was edited: it stays picked
            loads_->SetSelection(kept);
        remove_->Enable(pickedLoad() != nullptr);
    }

    void SectionPanel::showStrain()
    {
        strains_.clear();
        if (actions_.showStrain)
            actions_.showStrain(strain_->GetValue(), weight_->GetValue());
        showStrainText();
    }

    void SectionPanel::ShowStrain(const StrainReport& report)
    {
        strains_[report.model] = strainOf(report.name, report.worst);
        if (const auto* joint = report.worstJoint())
            strains_[report.model] += " " + jointStrainOf(*joint);
        if (report.isBare)
            strains_[report.model] += " " + tr("section.loads.bare_joint");
        if (report.isLoose)
            strains_[report.model] += " " + tr("section.warning.loose_load");
        if (!report.isSure)
            strains_[report.model] += " " + tr("section.warning.unsure_load");
        showStrainText();
    }

    void SectionPanel::ShowModels(const std::vector<application::service::ModelId>& models)
    {
        models_ = models;
        if (std::erase_if(strains_, [&](const auto& said) { return std::ranges::find(models_, said.first) == models_.end(); }) > 0)
            showStrainText();
        enableGuide();
        showText();
    }

    bool SectionPanel::isCurrent(const Outcome& outcome) const
    {
        return outcome.models.empty() || std::ranges::any_of(outcome.models, [&](application::service::ModelId id) { return std::ranges::find(models_, id) != models_.end(); });
    }

    void SectionPanel::showStrainText()
    {
        wxString text = strain_->GetValue() ? tr("section.loads.legend") : wxString();
        for (const auto& [model, said] : strains_)
            text += "\n\n" + said;
        strainText_->SetLabelText(text);
        strainText_->Wrap(FromDIP(kPageTextWidth));
        FitInside();
        Layout();
    }

    void SectionPanel::enableGuide()
    {
        guide_->Enable(running_ == 0 && !history_.plans(models_).empty());
        play_->Enable(guide_->IsEnabled());
        whole_->Enable(guide_->IsEnabled());
    }

    void SectionPanel::startOver()
    {
        if (running_ == 0)
            outcomes_.clear();
    }

    void SectionPanel::split()
    {
        if (!actions_.split)
            return;
        startOver();
        // Added after: a model can be over before this returns.
        running_ += static_cast<std::ptrdiff_t>(actions_.split(GetOptions()));
        enableGuide();
        showText();
    }

    void SectionPanel::followSplit()
    {
        const auto now = std::chrono::steady_clock::now();
        bar_->Advance(std::chrono::duration<double>(now - std::exchange(followed_, now)).count());
        const auto status = actions_.splitStatus ? actions_.splitStatus() : std::nullopt;
        if (!status)
            return;
        bar_->SetDone(status->done);
        const auto text = [&] {
            switch (status->stage)
            {
                case SplitStage::Cutting:
                    return status->cuts == 0 ? tr("section.stage.searching") : tr("section.stage.cutting", {{"count", wxString::Format("%zu", status->cuts)}});
                case SplitStage::Joining:
                    return tr("section.stage.joining");
                case SplitStage::Finishing:
                    return tr("section.stage.finishing", {{"count", wxString::Format("%zu", status->joints)}});
                case SplitStage::Reading:
                default:
                    return tr("section.running");
            }
        }();
        if (doing_->GetLabelText() != text)
            doing_->SetLabelText(text);
    }

    void SectionPanel::ShowResult(const std::optional<SectionReport>& report)
    {
        --running_;
        std::vector<wxString> results;
        if (!report)
            results.push_back(tr("section.failed"));
        else if (const wxString name = wxString::FromUTF8(report->name); report->cuts == 0)
            results.push_back(tr("section.result_fits", {{"name", name}}));
        else if (report->byHand)
            results.push_back(tr("section.result_cut", {{"parts", wxString::Format("%zu", report->models.size())}, {"joints", wxString::Format("%zu", report->joints)}, {"name", name}}));
        else
            results.push_back(tr("section.result", {{"parts", wxString::Format("%zu", report->models.size())},
                                                    {"joints", wxString::Format("%zu", report->joints)},
                                                    {"plates", wxString::Format("%zu", report->plates)},
                                                    {"support", wxString::Format("%.1f", report->supportVolume / 1000.0)},
                                                    {"name", name}}));
        if (report)
        {
            const auto shown = [](const std::string& text) { return wxString::FromUTF8(text); };
            if (!report->jointTypes.empty())
            {
                wxString types;
                for (const auto& type : report->jointTypes)
                    types += (types.empty() ? wxString() : wxString(", ")) + shown(type);
                results.push_back(tr("section.joint_types", {{"types", types}}));
            }
            if (report->safety > kSafest) // or infinite: no joint bears anything
                results.push_back(tr("section.result_safe", {{"times", wxString::Format("%.0f", kSafest)}}));
            else if (report->safety > 0.0)
                results.push_back(tr("section.result_safety", {{"times", wxString::Format("%.1f", report->safety)}}));
            std::ranges::transform(report->pieces, std::back_inserter(results), shown);
            std::ranges::transform(report->warnings, std::back_inserter(results), shown);
            if (strain_->GetValue() && !report->shades.empty()) // the parts are drawn as strained as they are together
            {
                strains_[report->models.front()] = strainOf(report->name, report->strain);
                showStrainText();
            }
        }
        Outcome outcome;
        for (const auto& result : results)
            outcome.text += result + "\n\n";
        if (report)
        {
            outcome.models = report->models;
            history_.add(*report);
            history_.prune(actions_.knownModels ? actions_.knownModels() : models_); // their meshes can be large
        }
        outcomes_.push_back(std::move(outcome));
        enableGuide();
        showText();
    }

    void SectionPanel::showText()
    {
        wxString text = std::accumulate(outcomes_.begin(), outcomes_.end(), wxString(), [this](const wxString& before, const Outcome& outcome) { return isCurrent(outcome) ? before + outcome.text : before; });
        if (const bool isRunning = running_ > 0; isRunning != following_.IsRunning())
        {
            constexpr int kFrame = 33; // ms
            bar_->Show(isRunning);
            doing_->Show(isRunning);
            if (isRunning)
            {
                bar_->Reset();
                doing_->SetLabelText(tr("section.running"));
                followed_ = std::chrono::steady_clock::now();
                following_.Start(kFrame);
            }
            else
                following_.Stop();
        }
        result_->SetLabelText(text.Trim());
        result_->Wrap(FromDIP(kPageTextWidth));
        FitInside();
        Layout();
    }
} // namespace ui::panels
