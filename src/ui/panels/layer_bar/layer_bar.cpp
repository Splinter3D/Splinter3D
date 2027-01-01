#include "layer_bar.hpp"

#include "ui/framework/wx/flags/flags.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"
#include "ui/icons/Icons.hpp"
#include "ui/widgets/timeline/timeline.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <set>
#include <string>
#include <utility>
#include <wx/bitmap.h>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/image.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#include <wx/statbmp.h>
#include <wx/stattext.h>
#include <wx/wrapsizer.h>

using application::service::LineKind;
using application::service::SlicedPlate;
using ui::framework::wx::combineFlags;
using ui::framework::wx::locale::tr;
using ui::framework::wx::theme::Role;
using ui::framework::wx::theme::ThemeManager;

namespace ui::panels
{
    namespace
    {
        constexpr int kGap   = 8; // DIPs
        constexpr int kIcon  = 18;
        constexpr int kPatch = 12; // of a colour
        constexpr int kLeap  = 10; // layers

        wxString number(std::size_t value)
        {
            return wxString::Format("%zu", value);
        }

        wxString nameOf(const application::service::ShownLayer& shown, std::size_t item)
        {
            return wxString::FromUTF8(shown.print->models.at(shown.onPlate().items.at(item).model).name);
        }

        wxBitmap patchOf(LineKind kind, int side)
        {
            const auto colour = application::service::colourOf(kind);
            wxImage    patch(side, side, false);
            patch.SetRGB(wxRect(0, 0, side, side), colour.red, colour.green, colour.blue);
            return {patch};
        }
    } // namespace

    LayerBar::LayerBar(wxWindow* parent, Actions actions)
        : wxPanel(parent, wxID_ANY)
        , actions_(std::move(actions))
        , kinds_(new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES))
    {
        plates_ = new wxChoice(this, wxID_ANY);
        plates_->SetToolTip(tr("layers.plate_tooltip"));
        plates_->Bind(wxEVT_CHOICE, [this](wxCommandEvent& event) {
            const auto plate = static_cast<std::size_t>(std::max(event.GetSelection(), 0));
            actions_.show(plate, print_->plates.at(plate).layers.size()); // all of it
        });
        models_ = new wxButton(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        models_->SetToolTip(tr("layers.models_tooltip"));
        models_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { chooseModels(); });
        text_ = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, combineFlags(wxST_NO_AUTORESIZE, wxST_ELLIPSIZE_END));
        save_ = new wxButton(this, wxID_ANY, tr("layers.save"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        save_->SetToolTip(tr("layers.save_tooltip"));
        ThemeManager::setRole(save_, Role::Primary);
        save_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { actions_.save(); });
        close_ = new wxButton(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        close_->SetBitmap(icons::MakeIcon(icons::closeSvg, kIcon));
        close_->SetToolTip(tr("layers.close"));
        close_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { actions_.close(); });
        timeline_ = new widgets::Timeline(this, {.seek     = [this](double layer) { goTo(layer); },
                                                 .step     = [this](bool forward) { goTo(timeline_->GetTime() + (forward ? kLeap : -kLeap)); },
                                                 .playStop = nullptr});
        timeline_->SetName(tr("layers.slider"));

        const int gap = FromDIP(kGap);
        auto*     top = new wxBoxSizer(wxHORIZONTAL);
        top->Add(plates_, 0, combineFlags(wxALIGN_CENTER_VERTICAL, wxRIGHT), gap);
        top->Add(models_, 0, combineFlags(wxALIGN_CENTER_VERTICAL, wxRIGHT), gap);
        top->Add(text_, 1, combineFlags(wxALIGN_CENTER_VERTICAL, wxRIGHT), gap);
        top->Add(save_, 0, combineFlags(wxALIGN_CENTER_VERTICAL, wxRIGHT), gap / 2);
        top->Add(close_, 0, wxALIGN_CENTER_VERTICAL);
        auto* root = new wxBoxSizer(wxVERTICAL);
        root->Add(top, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT, wxTOP), gap);
        root->Add(timeline_, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT, wxTOP), gap);
        root->Add(kinds_, 0, combineFlags(wxEXPAND, wxALL), gap);
        SetSizer(root);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& event) {
            event.Skip();
            if (IsShown() && fitKinds())
                CallAfter([this] { GetParent()->Layout(); });
        });
        Hide();
    }

    void LayerBar::goTo(double layer)
    {
        actions_.show(plate_, static_cast<std::size_t>(std::lround(std::max(layer, 0.0))));
    }

    void LayerBar::begin(const ShownLayer& shown)
    {
        if (shown.print != print_)
        {
            wxArrayString names;
            for (std::size_t i = 1; i <= shown.print->plates.size(); ++i)
                names.Add(tr("layers.plate", {{"number", number(i)}, {"count", number(shown.print->plates.size())}}));
            plates_->Set(names);
            plates_->Show(names.size() > 1);
        }
        print_ = shown.print;
        plate_ = shown.plate;
        plates_->SetSelection(static_cast<int>(plate_));
        const auto& plate = shown.onPlate();
        timeline_->SetSpan(plate.layers.empty() ? 0.0 : static_cast<double>(plate.layers.size() - 1), {});
        listKinds(plate);
    }

    void LayerBar::chooseModels()
    {
        const auto shown = actions_.shown();
        if (!shown)
            return;
        wxMenu     menu;
        const auto add = [&](const wxString& label, bool isOn, const application::service::ChosenModels& models) {
            auto* entry = menu.AppendCheckItem(wxID_ANY, wxControl::EscapeMnemonics(label));
            entry->Check(isOn);
            menu.Bind(wxEVT_MENU, [this, models](wxCommandEvent&) { actions_.only(models); }, entry->GetId());
        };
        add(tr("layers.all_models"), shown->models.empty(), {});
        menu.AppendSeparator();
        const auto& items = shown->onPlate().items;
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            const bool isOn   = shown->models.contains(i);
            auto       models = shown->models;
            if (isOn)
                models.erase(i);
            else
                models.insert(i);
            add(nameOf(*shown, i), isOn, models);
        }
        if (!actions_.popUp || !actions_.popUp(menu))
            models_->PopupMenu(&menu, wxPoint(0, models_->GetSize().y));
    }

    void LayerBar::nameModels(const ShownLayer& shown)
    {
        constexpr std::size_t kMost = 24; // characters
        const std::size_t     count = shown.onPlate().items.size();
        wxString              label = tr("layers.all_models");
        if (shown.models.size() == 1)
            label = nameOf(shown, *shown.models.begin());
        else if (!shown.models.empty())
            label = tr("layers.some_models", {{"number", number(shown.models.size())}, {"count", number(count)}});
        if (label.length() > kMost)
            label = label.Left(kMost - 1) + wxString::FromUTF8("\xE2\x80\xA6");
        label += wxString::FromUTF8(" \xE2\x96\xBE"); // it opens
        const bool isOther = models_->GetLabelText() != label || models_->IsShown() != (count > 1);
        models_->Show(count > 1);
        if (!isOther)
            return;
        models_->SetLabelText(label);
        models_->SetMinSize(models_->GetBestSize());
        Layout();
    }

    void LayerBar::listKinds(const SlicedPlate& plate)
    {
        std::set<LineKind> found;
        for (const auto& layer : plate.layers) // both around the models are in one colour
            std::ranges::transform(layer.paths, std::inserter(found, found.end()), [](const auto& path) { return path.kind == LineKind::Skirt ? LineKind::Brim : path.kind; });
        kinds_->Clear(true);
        for (const auto kind : application::service::kLineKinds)
        {
            if (!found.contains(kind))
                continue;
            auto* entry = new wxBoxSizer(wxHORIZONTAL);
            auto* name  = new wxStaticText(this, wxID_ANY, tr("layers.kind." + std::string(application::service::idOf(kind))));
            entry->Add(new wxStaticBitmap(this, wxID_ANY, patchOf(kind, FromDIP(kPatch))), 0, combineFlags(wxALIGN_CENTER_VERTICAL, wxRIGHT), FromDIP(kGap / 2));
            entry->Add(name, 0, wxALIGN_CENTER_VERTICAL);
            kinds_->Add(entry, 0, wxRIGHT, FromDIP(2 * kGap));
        }
        ThemeManager::get().apply(this); // what was just made
        fitKinds();
    }

    bool LayerBar::fitKinds()
    {
        const int before = kinds_->GetMinSize().y;
        const int width  = GetParent()->GetClientSize().x - 2 * FromDIP(kGap);
        kinds_->SetMinSize(wxSize(0, 0)); // of this width, it says how high it is only once asked so
        kinds_->InformFirstDirection(wxHORIZONTAL, width, -1);
        const int height = kinds_->CalcMin().y;
        kinds_->SetMinSize(wxSize(0, height));
        InvalidateBestSize();
        return height != before;
    }

    void LayerBar::Follow()
    {
        const auto shown = actions_.shown();
        if (shown && (shown->print != print_ || shown->plate != plate_))
        {
            begin(*shown);
            if (IsShown())
                GetParent()->Layout();
        }
        if (const bool isOn = shown.has_value(); isOn != IsShown())
        {
            Show(isOn);
            GetParent()->Layout();
        }
        if (!shown)
        {
            print_.reset(); // it can be large
            return;
        }
        nameModels(*shown);
        const auto& layers = shown->onPlate().layers;
        timeline_->SetTime(static_cast<double>(shown->layer));
        const double height = layers.empty() ? 0.0 : layers.at(shown->layer).top;
        if (const wxString text = tr("layers.at", {{"number", number(layers.empty() ? 0 : shown->layer + 1)}, {"count", number(layers.size())}, {"height", wxString::Format("%.2f", height)}}); text_->GetLabelText() != text)
            text_->SetLabelText(text);
    }
} // namespace ui::panels
