#include "scale_panel.hpp"

#include "platform/settings/settings_registry.hpp"
#include "target_list.hpp"
#include "ui/framework/wx/locale/locale.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>

using application::service::kLengthUnits;
using application::service::LengthUnitInfo;
using platform::settings::SettingsRegistry;
using ui::framework::wx::locale::tr;

namespace ui::toolbars
{
    namespace
    {
        constexpr int    kFieldWidth = 92; // DIPs
        constexpr int    kUnitWidth  = 64;
        constexpr double kSmallest   = 0.01;  // mm
        constexpr double kLargest    = 1.0e6; // mm: a kilometer
        constexpr double kFewest     = 0.001; // percent
        constexpr double kMost       = 1.0e7; // percent

        void declareSettings()
        {
            std::vector<platform::settings::Choice> units(kLengthUnits.size());
            std::ranges::transform(kLengthUnits, units.begin(), [](const auto& info) { return platform::settings::Choice{info.symbol, ""}; });
            auto& settings = SettingsRegistry::getInstance();
            settings.add({kScaleUnitSetting, "", "", "", platform::settings::Kind::Choice, "mm", std::move(units)});
            settings.add({kScaleKeepSetting, "", "", "", platform::settings::Kind::Toggle, "1", {}});
        }

        wxSpinCtrlDouble* makeField(wxWindow* parent, double smallest, double largest, double step, int digits)
        {
            auto* field = new wxSpinCtrlDouble(parent, wxID_ANY, "", wxDefaultPosition, wxSize(parent->FromDIP(kFieldWidth), -1),
                                               wxSP_ARROW_KEYS, smallest, largest, smallest, step);
            field->SetDigits(static_cast<unsigned>(digits));
            return field;
        }
    } // namespace

    ScalePanel::ScalePanel(wxWindow* parent)
        : wxPanel(parent, wxID_ANY)
        , targets_(makeTargetList(this))
    {
        declareSettings();
        auto*      fields = new wxBoxSizer(wxHORIZONTAL);
        const auto add    = [&](wxWindow* window, int gap) { fields->Add(window, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(gap)); };

        add(targets_, 20);
        const std::array<const char*, 3> axes{"X", "Y", "Z"};
        for (std::size_t axis = 0; axis < axes.size(); ++axis)
        {
            add(new wxStaticText(this, wxID_ANY, axes[axis]), 4);
            sizes_[axis] = makeField(this, 0.0, kLargest, 1.0, 2);
            sizes_[axis]->SetToolTip(tr("toolbar.scale.size_tooltip"));
            sizes_[axis]->Bind(wxEVT_SPINCTRLDOUBLE, [this, axis](wxSpinDoubleEvent&) { onSizeEdited(axis); });
            add(sizes_[axis], 10);
        }

        wxArrayString symbols;
        for (const auto& info : kLengthUnits)
            symbols.Add(info.symbol);
        units_ = new wxChoice(this, wxID_ANY, wxDefaultPosition, wxSize(FromDIP(kUnitWidth), -1), symbols);
        units_->SetToolTip(tr("toolbar.scale.unit_tooltip"));
        units_->SetStringSelection(wxString::FromUTF8(SettingsRegistry::getInstance().get(kScaleUnitSetting)));
        units_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { onUnitPicked(); });
        add(units_, 20);

        percent_ = makeField(this, kFewest, kMost, 10.0, 1);
        percent_->SetToolTip(tr("toolbar.scale.percent_tooltip"));
        percent_->Bind(wxEVT_SPINCTRLDOUBLE, [this](wxSpinDoubleEvent&) { onPercentEdited(); });
        add(percent_, 4);
        add(new wxStaticText(this, wxID_ANY, "%"), 20);

        keep_ = new wxCheckBox(this, wxID_ANY, tr("toolbar.scale.keep"));
        keep_->SetToolTip(tr("toolbar.scale.keep_tooltip"));
        keep_->SetValue(SettingsRegistry::getInstance().isOn(kScaleKeepSetting));
        keep_->Bind(wxEVT_CHECKBOX, [](wxCommandEvent& event) { SettingsRegistry::getInstance().set(kScaleKeepSetting, event.IsChecked() ? "1" : "0"); });
        add(keep_, 0);

        auto* layout = new wxBoxSizer(wxVERTICAL);
        layout->Add(fields, 0, wxALL, FromDIP(10));
        SetSizer(layout);
        showSize();
    }

    const LengthUnitInfo& ScalePanel::unit() const
    {
        return kLengthUnits.at(static_cast<std::size_t>(std::max(0, units_->GetSelection())));
    }

    void ScalePanel::Show(const std::optional<Size>& size)
    {
        size_ = size;
        showSize();
    }

    void ScalePanel::SetOnScaled(std::function<void(const std::array<double, 3>& factors)> callback)
    {
        on_scaled_ = std::move(callback);
    }

    void ScalePanel::showSize()
    {
        for (std::size_t axis = 0; axis < sizes_.size(); ++axis)
        {
            auto* field = sizes_[axis];
            field->SetDigits(static_cast<unsigned>(unit().digits));
            field->SetIncrement(unit().step);
            field->SetRange(0.0, kLargest / unit().millimeters);
            field->SetValue(size_ ? size_->millimeters[axis] / unit().millimeters : 0.0);
            field->Enable(size_ && size_->millimeters[axis] > 0.0); // a flat model has nothing to stretch that way
        }
        percent_->SetValue(size_ ? size_->percent : 100.0);
        percent_->Enable(size_.has_value());
    }

    void ScalePanel::onUnitPicked()
    {
        SettingsRegistry::getInstance().set(kScaleUnitSetting, unit().symbol);
        showSize();
    }

    void ScalePanel::onSizeEdited(std::size_t axis)
    {
        if (!size_ || size_->millimeters[axis] <= 0.0)
            return;
        const double wanted = std::clamp(sizes_[axis]->GetValue() * unit().millimeters, kSmallest, kLargest);
        const double factor = wanted / size_->millimeters[axis];
        if (keep_->GetValue())
            scale({factor, factor, factor});
        else
        {
            std::array<double, 3> factors{1.0, 1.0, 1.0};
            factors[axis] = factor;
            scale(factors);
        }
    }

    void ScalePanel::onPercentEdited()
    {
        if (!size_ || size_->percent <= 0.0)
            return;
        const double factor = percent_->GetValue() / size_->percent;
        scale({factor, factor, factor});
    }

    void ScalePanel::scale(const std::array<double, 3>& factors)
    {
        if (!size_)
            return;
        // The size asked for, at once: the next edit starts from it, though the model may take a while to follow.
        for (std::size_t axis = 0; axis < factors.size(); ++axis)
            size_->millimeters[axis] *= factors[axis];
        size_->percent *= std::cbrt(factors[0] * factors[1] * factors[2]);
        showSize();
        if (on_scaled_ && factors != std::array{1.0, 1.0, 1.0})
            on_scaled_(factors);
    }
} // namespace ui::toolbars
