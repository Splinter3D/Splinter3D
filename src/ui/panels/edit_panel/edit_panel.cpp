#include "edit_panel.hpp"

#include "platform/settings/settings_registry.hpp"
#include "ui/framework/wx/flags/flags.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"
#include "ui/panels/page_controls.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/numformatter.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/tglbtn.h>
#include <wx/weakref.h>
#include <wx/wrapsizer.h>

using application::service::Combination;
using application::service::HandJoint;
using application::service::HandJointKind;
using application::service::Solid;
using application::service::SolidKind;
using application::tasks::Edited;
using application::tasks::EditReport;
using application::tasks::OnModel;
using application::tasks::SceneEditor;
using platform::settings::SettingsRegistry;
using ui::framework::wx::combineFlags;
using ui::framework::wx::locale::tr;
using ui::framework::wx::theme::Role;
using ui::framework::wx::theme::ThemeManager;

namespace ui::panels
{
    namespace
    {
        constexpr int    kGap     = kPageGap;
        constexpr double kLargest = 2000.0; // mm

        // What the sizes of each kind of solid are, in the order Solid has them; fewer than three for some.
        constexpr std::array<std::array<const char*, 3>, 5> kSizeNames{{{"along_x", "along_y", "height"},
                                                                        {"diameter", "height", nullptr},
                                                                        {"diameter", "top", "height"},
                                                                        {"diameter", nullptr, nullptr},
                                                                        {"diameter", "hole", "height"}}};

        wxFlexGridSizer* addGrid(wxSizer* layout)
        {
            auto* grid = new wxFlexGridSizer(2, kGap / 2, kGap);
            grid->AddGrowableCol(1);
            layout->AddSpacer(kGap / 2);
            layout->Add(grid, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kGap);
            return grid;
        }

        wxStaticText* addRow(wxFlexGridSizer* grid, const wxString& label, wxWindow* field)
        {
            auto* name = new wxStaticText(field->GetParent(), wxID_ANY, label);
            name->MoveBeforeInTabOrder(field);
            grid->Add(name, 0, wxALIGN_CENTER_VERTICAL);
            grid->Add(field, 0, wxEXPAND);
            return name;
        }

        wxChoice* makeChoice(wxWindow* box, const wxArrayString& names = {})
        {
            auto* choice = new wxChoice(box, wxID_ANY, wxDefaultPosition, wxSize(1, -1), names);
            if (!names.empty())
                choice->SetSelection(0);
            return choice;
        }

        wxButton* addButton(wxWindow* box, wxSizer* layout, const wxString& label, const wxString& tooltip)
        {
            auto* button = new wxButton(box, wxID_ANY, label, wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
            button->SetToolTip(tooltip);
            layout->Add(button, 0, combineFlags(wxRIGHT, wxBOTTOM), kGap / 2);
            return button;
        }

        // Lists parts again, and keeps the one that was picked.
        void list(wxChoice* choice, const std::vector<EditPanel::Part>& parts, const std::optional<EditPanel::ModelId>& picked)
        {
            choice->Clear();
            for (const auto& part : parts)
                choice->Append(part.name);
            const auto kept = std::ranges::find_if(parts, [&](const EditPanel::Part& part) { return picked && part.id == *picked; });
            if (!parts.empty())
                choice->SetSelection(kept == parts.end() ? 0 : static_cast<int>(kept - parts.begin()));
            choice->Enable(parts.size() > 1);
        }

        const EditPanel::Part* pickedIn(const wxChoice* choice, const std::vector<EditPanel::Part>& parts)
        {
            const int row = choice->GetSelection();
            return row >= 0 && static_cast<std::size_t>(row) < parts.size() ? &parts[static_cast<std::size_t>(row)] : nullptr;
        }

        std::optional<EditPanel::ModelId> idOf(const EditPanel::Part* part)
        {
            return part != nullptr ? std::optional(part->id) : std::nullopt;
        }

        wxString inMillimetres(double value)
        {
            return wxNumberFormatter::ToString(value, 2, wxNumberFormatter::Style_NoTrailingZeroes);
        }
    } // namespace

    EditPanel::EditPanel(wxWindow* parent, Actions actions)
        : wxScrolledWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL)
        , actions_(std::move(actions))
    {
        SetMinSize(wxSize(kPageWidth, -1));
        SetScrollRate(0, 10);
        auto* layout = new wxBoxSizer(wxVERTICAL);
        ThemeManager::setRole(addText(this, layout, tr("edit.title")), Role::Heading);
        ThemeManager::setRole(addText(this, layout, tr("edit.note"), kGap / 2), Role::Muted);
        addFitControls(layout);
        addJointControls(layout);
        addSolidControls(layout);
        addDrillControls(layout);
        addCombineControls(layout);
        addMeasureControls(layout);
        layout->AddSpacer(kGap);
        SetSizer(layout);

        // Clicks go back to selecting models once the page is out of sight.
        Bind(wxEVT_SHOW, [this](wxShowEvent& event) {
            if (!event.IsShown() && !IsBeingDeleted()) // then the 3D view may be gone already
                EndTool();
            event.Skip();
        });
        showSolid();
        RefreshSelection();
    }

    void EditPanel::addTool(wxWindow* box, wxSizer* layout, Tool tool, const char* label)
    {
        auto* toggle = new wxToggleButton(box, wxID_ANY, tr(label), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        toggle->Bind(wxEVT_TOGGLEBUTTON, [this, tool](wxCommandEvent& event) { useTool(tool, event.IsChecked()); });
        toggles_.at(static_cast<std::size_t>(tool)) = toggle;
        layout->Add(toggle, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);
        auto* text                                = addText(box, layout, "", kGap / 2);
        texts_.at(static_cast<std::size_t>(tool)) = text;
        text->Hide(); // until it says something
    }

    void EditPanel::addKept(wxSpinCtrlDouble* field, const char* key)
    {
        if (double value = 0.0; wxString::FromUTF8(SettingsRegistry::getInstance().get(key)).ToCDouble(&value))
            field->SetValue(value);
        field->Bind(wxEVT_SPINCTRLDOUBLE, [field, key](wxSpinDoubleEvent&) { SettingsRegistry::getInstance().set(key, toSavedText(field->GetValue()).utf8_string()); });
    }

    void EditPanel::addFitControls(wxSizer* page)
    {
        const auto [box, layout] = addGroup(this, page, tr("edit.fit.title"));
        ThemeManager::setRole(addText(box, layout, tr("edit.fit.note"), kGap / 2), Role::Muted);
        addTool(box, layout, Tool::Fit, "edit.fit.tool");
        auto* buttons = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
        turn_         = addButton(box, buttons, tr("edit.fit.turn"), tr("edit.fit.turn_tooltip"));
        turn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { turn(); });
        turn_->Disable();
        layout->Add(buttons, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT, wxTOP), kGap);
        layout->AddSpacer(kGap / 2);
    }

    void EditPanel::addJointControls(wxSizer* page)
    {
        const auto [box, layout] = addGroup(this, page, tr("edit.joint.title"));
        ThemeManager::setRole(addText(box, layout, tr("edit.joint.note"), kGap / 2), Role::Muted);
        auto*         grid = addGrid(layout);
        wxArrayString kinds;
        for (const char* kind : {"peg", "square_peg", "dowel", "magnet"})
            kinds.Add(tr(std::string("edit.joint.kinds.") + kind));
        jointKind_ = makeChoice(box, kinds);
        if (long kept = 0; wxString::FromUTF8(SettingsRegistry::getInstance().get(kEditJointSetting)).ToLong(&kept) && kept >= 0 && kept < static_cast<long>(kinds.size()))
            jointKind_->SetSelection(static_cast<int>(kept));
        jointKind_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { onJointKind(); });
        addRow(grid, tr("edit.joint.kind"), jointKind_);
        jointOn_ = makeChoice(box);
        jointOn_->SetToolTip(tr("edit.joint.on_tooltip"));
        jointOn_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
            if (tool_ == Tool::Joint)
                startTool();
        });
        addRow(grid, tr("edit.joint.on"), jointOn_);

        const HandJoint usual;
        jointSize_   = makeField(box, 1.0, 200.0, 1.0, usual.size, 1);
        jointLength_ = makeField(box, 0.5, 200.0, 1.0, usual.length, 1);
        clearance_   = makeField(box, 0.0, 2.0, 0.05, usual.clearance);
        jointLength_->SetToolTip(tr("edit.joint.length_tooltip"));
        addRow(grid, tr("edit.joint.size"), jointSize_);
        addRow(grid, tr("edit.joint.length"), jointLength_);
        addRow(grid, tr("edit.joint.clearance"), clearance_);
        addKept(jointSize_, kEditJointSizeSetting);
        addKept(jointLength_, kEditJointLengthSetting);
        addKept(clearance_, kEditClearanceSetting);
        addTool(box, layout, Tool::Joint, "edit.joint.tool");
        layout->AddSpacer(kGap);
    }

    void EditPanel::addSolidControls(wxSizer* page)
    {
        const auto [box, layout] = addGroup(this, page, tr("edit.solids.title"));
        layout->AddSpacer(kGap / 2);
        wxArrayString kinds;
        for (const char* kind : {"box", "cylinder", "cone", "sphere", "tube"})
            kinds.Add(tr(std::string("edit.solids.") + kind));
        solid_ = makeChoice(box, kinds);
        solid_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { showSolid(); });
        layout->Add(solid_, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kGap);
        auto* grid = addGrid(layout);
        for (std::size_t i = 0; i < sizes_.size(); ++i)
        {
            sizes_[i]     = makeField(box, 0.1, kLargest, 1.0, Solid().sizes[i]);
            sizeNames_[i] = addRow(grid, "", sizes_[i]);
        }
        layout->AddSpacer(kGap);
        auto* buttons = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
        addButton(box, buttons, tr("edit.solids.add"), tr("edit.solids.add_tooltip"))->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { addSolid(); });
        layout->Add(buttons, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kGap);
        layout->AddSpacer(kGap / 2);
    }

    void EditPanel::addDrillControls(wxSizer* page)
    {
        const auto [box, layout]               = addGroup(this, page, tr("edit.drill.title"));
        auto*                             grid = addGrid(layout);
        const application::service::Drill usual;
        drillDiameter_ = makeField(box, 0.2, kLargest, 0.5, usual.diameter);
        drillDepth_    = makeField(box, 0.1, kLargest, 1.0, usual.depth);
        addRow(grid, tr("edit.solids.diameter"), drillDiameter_);
        addRow(grid, tr("edit.drill.depth"), drillDepth_);
        addKept(drillDiameter_, kEditDrillDiameterSetting);
        addKept(drillDepth_, kEditDrillDepthSetting);
        drillThrough_ = new wxCheckBox(box, wxID_ANY, tr("edit.drill.through"));
        drillThrough_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& event) { drillDepth_->Enable(!event.IsChecked()); });
        layout->Add(drillThrough_, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);
        addTool(box, layout, Tool::Drill, "edit.drill.tool");
        addTool(box, layout, Tool::Ground, "edit.ground.tool");

        layout->AddSpacer(kGap);
        auto* mirrors = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
        for (std::size_t axis = 0; axis < mirrors_.size(); ++axis)
        {
            const wxString name = wxString("XYZ").Mid(axis, 1);
            mirrors_[axis]      = addButton(box, mirrors, tr("edit.mirror", {{"axis", name}}), tr("edit.mirror_tooltip", {{"axis", name}}));
            mirrors_[axis]->Bind(wxEVT_BUTTON, [this, axis](wxCommandEvent&) {
                if (actions_.mirror)
                    actions_.mirror(axis);
            });
        }
        layout->Add(mirrors, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kGap);
        layout->AddSpacer(kGap / 2);
    }

    void EditPanel::addCombineControls(wxSizer* page)
    {
        const auto [box, layout] = addGroup(this, page, tr("edit.combine.title"));
        auto* grid               = addGrid(layout);
        combineOn_               = makeChoice(box);
        addRow(grid, tr("edit.combine.change"), combineOn_);
        combineKeep_ = new wxCheckBox(box, wxID_ANY, tr("edit.combine.keep"));
        layout->Add(combineKeep_, 0, combineFlags(wxLEFT, wxRIGHT, wxTOP), kGap);
        layout->AddSpacer(kGap);
        auto* buttons = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
        subtract_     = addButton(box, buttons, tr("edit.combine.subtract"), tr("edit.combine.subtract_tooltip"));
        intersect_    = addButton(box, buttons, tr("edit.combine.intersect"), tr("edit.combine.intersect_tooltip"));
        subtract_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { combine(Combination::Without); });
        intersect_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { combine(Combination::Common); });
        layout->Add(buttons, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kGap);
        texts_.at(static_cast<std::size_t>(About::Combine)) = addText(box, layout, "", 0);
        layout->AddSpacer(kGap);
    }

    void EditPanel::addMeasureControls(wxSizer* page)
    {
        const auto [box, layout] = addGroup(this, page, tr("edit.measure.title"));
        addTool(box, layout, Tool::Measure, "edit.measure.tool");
        layout->AddSpacer(kGap);
    }

    void EditPanel::say(About about, const wxString& text)
    {
        auto* shown = texts_.at(static_cast<std::size_t>(about));
        if (shown->GetLabelText() == text)
            return;
        shown->SetLabelText(text);
        shown->Show(!text.empty());
        shown->Wrap(FromDIP(kPageTextWidth));
        FitInside();
        Layout();
    }

    void EditPanel::RefreshSelection()
    {
        const auto mine    = idOf(pickedIn(jointOn_, parts_));
        const auto changed = idOf(pickedIn(combineOn_, parts_));
        parts_             = actions_.selected ? actions_.selected() : std::vector<Part>();
        list(jointOn_, parts_, mine);
        list(combineOn_, parts_, changed);

        const bool canJoin = parts_.size() == 2;
        if (!canJoin && tool_ == Tool::Joint)
            EndTool();
        toggles_.at(static_cast<std::size_t>(Tool::Joint))->Enable(canJoin);
        if (!canJoin || tool_ != Tool::Joint)
            say(About::Joint, canJoin ? wxString() : tr("edit.joint.select"));
        const bool canCombine = parts_.size() > 1;
        subtract_->Enable(canCombine);
        intersect_->Enable(canCombine);
        if (!canCombine)
            say(About::Combine, tr("edit.combine.select"));
        else if (texts_.at(static_cast<std::size_t>(About::Combine))->GetLabelText() == tr("edit.combine.select"))
            say(About::Combine, "");
        for (auto* mirror : mirrors_)
            mirror->Enable(!parts_.empty());
    }

    const EditPanel::Part* EditPanel::mainPart() const
    {
        return parts_.size() == 2 ? pickedIn(jointOn_, parts_) : nullptr;
    }

    const EditPanel::Part* EditPanel::otherPart() const
    {
        const Part* mine = mainPart();
        if (mine == nullptr)
            return nullptr;
        return mine == parts_.data() ? &parts_[1] : parts_.data();
    }

    void EditPanel::useTool(Tool tool, bool on)
    {
        EndTool();
        if (!on)
            return;
        tool_   = tool;
        joints_ = 0;
        toggles_.at(static_cast<std::size_t>(tool))->SetValue(true);
        if (actions_.pick)
            actions_.pick([page = wxWeakRef<EditPanel>(this)](ModelId id, const SurfacePoint& where) {
                if (page)
                    page->onPicked(id, where);
            });
        startTool();
    }

    bool EditPanel::EndTool()
    {
        if (!tool_)
            return false;
        toggles_.at(static_cast<std::size_t>(*tool_))->SetValue(false);
        if (*tool_ != Tool::Measure) // what was measured can still be read
            say(static_cast<About>(*tool_), "");
        tool_.reset();
        first_.reset();
        if (actions_.pick)
            actions_.pick(nullptr);
        if (actions_.showPoints)
            actions_.showPoints({});
        if (actions_.setAside)
            actions_.setAside(std::nullopt);
        return true;
    }

    void EditPanel::startTool()
    {
        switch (*tool_)
        {
            case Tool::Fit:
                say(About::Fit, tr("edit.fit.first"));
                break;
            case Tool::Joint:
                if (actions_.setAside)
                    actions_.setAside(idOf(otherPart()));
                if (const Part* mine = mainPart())
                    say(About::Joint, tr("edit.joint.click", {{"name", mine->name}}));
                break;
            case Tool::Drill:
                say(About::Drill, tr("edit.drill.click"));
                break;
            case Tool::Ground:
                say(About::Ground, tr("edit.ground.click"));
                break;
            case Tool::Measure:
                say(About::Measure, tr("edit.measure.first"));
                break;
            default:
                break;
        }
    }

    void EditPanel::onPicked(ModelId id, const SurfacePoint& where)
    {
        if (!tool_)
            return;
        const OnModel clicked{id, where};
        switch (*tool_)
        {
            case Tool::Fit:
                fit(clicked);
                break;
            case Tool::Joint:
                join(clicked);
                break;
            case Tool::Drill:
                drill(clicked);
                break;
            case Tool::Ground:
                ground(clicked);
                break;
            case Tool::Measure:
                measure(clicked);
                break;
            default:
                break;
        }
    }

    void EditPanel::edit(About about, const Make& make, std::function<void(const EditReport&)> done)
    {
        if (!actions_.edit)
            return;
        say(about, tr("edit.working"));
        // Weak: a task cancelled while the window goes is told too.
        auto told = [page = wxWeakRef<EditPanel>(this), about, done = std::move(done)](const EditReport& report) {
            if (!page)
                return;
            if (!report.problem.empty())
                page->say(about, tr("edit.failed", {{"problem", wxString::FromUTF8(report.problem)}}));
            else if (report.models.empty()) // cancelled
                page->say(about, "");
            else
                done(report);
        };
        actions_.edit([&make, &told](application::service::SceneService& scene, SceneEditor& editor) { return make(scene, editor, told); });
    }

    void EditPanel::fit(const OnModel& where)
    {
        const auto show = [this](const std::vector<Vec3>& points) {
            if (actions_.showPoints)
                actions_.showPoints(points);
        };
        if (!first_ || first_->model == where.model)
        {
            first_ = where;
            show({where.where.at});
            say(About::Fit, tr("edit.fit.second"));
            return;
        }
        const OnModel moving = *std::exchange(first_, std::nullopt);
        show({});
        edit(
            About::Fit, [&](auto& scene, auto& editor, Edited told) { return application::tasks::fitTask(scene, editor, moving, where, std::move(told)); },
            [this, moving, where](const EditReport& /*report*/) {
                fitted_ = Fitted{moving.model, where.where};
                turn_->Enable();
                if (actions_.select)
                    actions_.select({where.model, moving.model});
                // The next joint goes on the one that stayed: it is often below, where its side can be seen.
                if (const auto still = std::ranges::find(parts_, where.model, &Part::id); still != parts_.end())
                    jointOn_->SetSelection(static_cast<int>(still - parts_.begin()));
                say(About::Fit, tr("edit.fit.done"));
            });
    }

    void EditPanel::turn()
    {
        constexpr double kQuarter = 90.0; // degrees
        const auto       box      = fitted_ && actions_.bounds ? actions_.bounds({fitted_->model}) : std::nullopt;
        if (!box)
            return;
        const SurfacePoint around{box->center(), fitted_->against.normal};
        edit(
            About::Fit, [&](auto& scene, auto& editor, Edited told) { return application::tasks::turnTask(scene, editor, fitted_->model, around, kQuarter, std::move(told)); },
            [this](const EditReport& /*report*/) { say(About::Fit, tool_ == Tool::Fit ? tr("edit.fit.first") : wxString()); });
    }

    HandJoint EditPanel::joint() const
    {
        return {.kind = static_cast<HandJointKind>(jointKind_->GetSelection()), .size = jointSize_->GetValue(), .length = jointLength_->GetValue(), .clearance = clearance_->GetValue()};
    }

    void EditPanel::onJointKind()
    {
        // A magnet is a few millimetres thick: what suits a peg would go far too deep, and back.
        constexpr double kThin  = 2.0;
        const int        now    = jointKind_->GetSelection();
        const bool       magnet = now == static_cast<int>(HandJointKind::Magnet);
        const bool       was    = SettingsRegistry::getInstance().get(kEditJointSetting) == std::to_string(static_cast<int>(HandJointKind::Magnet));
        SettingsRegistry::getInstance().set(kEditJointSetting, std::to_string(now));
        if (magnet == was)
            return;
        jointLength_->SetValue(magnet ? kThin : HandJoint().length);
        SettingsRegistry::getInstance().set(kEditJointLengthSetting, toSavedText(jointLength_->GetValue()).utf8_string());
    }

    void EditPanel::join(const OnModel& where)
    {
        const Part* mine  = mainPart();
        const Part* other = otherPart();
        if (mine == nullptr || other == nullptr || where.model != mine->id)
        {
            startTool(); // says where to click
            return;
        }
        edit(
            About::Joint, [&](auto& scene, auto& editor, Edited told) { return application::tasks::jointTask(scene, editor, where, other->id, joint(), std::move(told)); },
            [this](const EditReport& /*report*/) { say(About::Joint, tr("edit.joint.done", {{"count", std::to_string(++joints_)}})); });
    }

    void EditPanel::drill(const OnModel& where)
    {
        const application::service::Drill how{drillDiameter_->GetValue(), drillThrough_->GetValue() ? 0.0 : drillDepth_->GetValue()};
        edit(
            About::Drill, [&](auto& scene, auto& editor, Edited told) { return application::tasks::drillTask(scene, editor, where.model, where.where, how, std::move(told)); },
            [this](const EditReport& /*report*/) { say(About::Drill, tr("edit.drill.done")); });
    }

    void EditPanel::ground(const OnModel& where)
    {
        edit(
            About::Ground, [&](auto& scene, auto& editor, Edited told) { return application::tasks::groundTask(scene, editor, where.model, where.where, std::move(told)); },
            [this](const EditReport& /*report*/) { say(About::Ground, tr("edit.ground.done")); });
    }

    void EditPanel::measure(const OnModel& where)
    {
        std::vector<Vec3> points;
        if (const auto first = std::exchange(first_, std::nullopt))
        {
            const auto made = application::service::measure(first->where, where.where);
            points          = {first->where.at, where.where.at};
            say(About::Measure, tr("edit.measure.result", {{"distance", inMillimetres(made.distance)},
                                                           {"x", inMillimetres(made.along.x)},
                                                           {"y", inMillimetres(made.along.y)},
                                                           {"z", inMillimetres(made.along.z)},
                                                           {"angle", wxNumberFormatter::ToString(made.angle, 1, wxNumberFormatter::Style_NoTrailingZeroes)}}));
        }
        else
        {
            first_ = where;
            points = {where.where.at};
            say(About::Measure, tr("edit.measure.second"));
        }
        if (actions_.showPoints)
            actions_.showPoints(points);
    }

    void EditPanel::showSolid()
    {
        const auto& names = kSizeNames.at(static_cast<std::size_t>(solid_->GetSelection()));
        for (std::size_t i = 0; i < names.size(); ++i)
        {
            sizeNames_[i]->Show(names[i] != nullptr);
            sizes_[i]->Show(names[i] != nullptr);
            if (names[i] != nullptr)
                sizeNames_[i]->SetLabelText(tr(std::string("edit.solids.") + names[i]));
        }
        FitInside();
        Layout();
    }

    void EditPanel::addSolid()
    {
        constexpr double kApart = 10.0; // mm from the other models
        const Solid      solid{static_cast<SolidKind>(solid_->GetSelection()), {sizes_[0]->GetValue(), sizes_[1]->GetValue(), sizes_[2]->GetValue()}};
        if (!solid.isPossible())
        {
            sizes_[1]->SetValue(0.5 * solid.sizes.x); // the hole of a tube, wider than it is
            return;
        }
        const auto all = actions_.bounds ? actions_.bounds({}) : std::nullopt;
        const Vec3 at  = all ? Vec3{all->max.x + kApart + 0.5 * solid.sizes.x, all->center().y, 0.0} : Vec3{};
        if (actions_.edit)
            actions_.edit([&](application::service::SceneService& scene, SceneEditor& editor) { return application::tasks::solidTask(scene, editor, solid, at); });
    }

    void EditPanel::combine(Combination how)
    {
        const Part* mine = pickedIn(combineOn_, parts_);
        if (mine == nullptr || parts_.size() < 2)
            return;
        std::vector<ModelId> others;
        for (const Part& part : parts_)
            if (part.id != mine->id)
                others.push_back(part.id);
        edit(
            About::Combine,
            [&](auto& scene, auto& editor, Edited told) { return application::tasks::combineTask(scene, editor, mine->id, {others, how, combineKeep_->GetValue()}, std::move(told)); },
            [this, name = mine->name](const EditReport& /*report*/) { say(About::Combine, tr("edit.combine.done", {{"name", name}})); });
    }
} // namespace ui::panels
