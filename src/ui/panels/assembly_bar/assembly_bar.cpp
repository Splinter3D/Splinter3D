#include "assembly_bar.hpp"

#include "ui/framework/wx/flags/flags.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/icons/Icons.hpp"
#include "ui/widgets/timeline/timeline.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/tglbtn.h>

namespace ui::panels
{
    using framework::wx::combineFlags;
    using framework::wx::locale::tr;

    namespace
    {
        constexpr int                   kGap  = 8;
        constexpr int                   kIcon = 18;
        constexpr std::array<double, 5> kSpeeds{0.25, 0.5, 1.0, 2.0, 4.0};
        constexpr int                   kUsual = 2; // of those

        wxString number(std::size_t value)
        {
            return wxString::Format("%zu", value);
        }

        wxString clock(double seconds)
        {
            const auto whole = static_cast<int>(std::floor(seconds));
            return wxString::Format("%d:%02d", whole / 60, whole % 60);
        }

        void setText(wxStaticText* label, const wxString& text)
        {
            if (label->GetLabelText() != text)
                label->SetLabelText(text);
        }
    } // namespace

    wxString describe(const application::service::AssemblyShow& show)
    {
        if (show.steps().empty())
            return {};
        const auto& step     = show.steps().at(show.step());
        const auto& assembly = show.motions().at(step.model).assembly();
        const auto  name     = wxString::FromUTF8(assembly.name);
        const auto  names    = application::service::namesOf(assembly, step.number);
        const auto& what     = assembly.steps.at(step.number);
        wxString    text     = show.isOver() ? tr("assembly.done", {{"name", name}})
                                             : tr("assembly.step", {{"number", number(step.number + 1)}, {"count", number(assembly.steps.size())}, {"above", wxString::FromUTF8(names.above)}, {"below", wxString::FromUTF8(names.below)}});
        if (show.isOver())
            return text;
        if (show.motions().size() > 1)
            text = name + ": " + text;
        if (length(what.slide) > 0.0)
            text += ", " + tr("assembly.slide");
        if (what.glue)
            text += ", " + tr("assembly.glue");
        return text;
    }

    AssemblyBar::AssemblyBar(wxWindow* parent, Actions actions)
        : wxPanel(parent, wxID_ANY)
        , actions_(std::move(actions))
    {
        previous_ = addButton(icons::previousSvg, "assembly.previous", [this] { actions_.change([](AssemblyShow& show) { show.toPrevious(); }); });
        play_     = addButton(icons::playSvg, "assembly.play", [this] { playOrStop(); });
        next_     = addButton(icons::nextSvg, "assembly.next", [this] { actions_.change([](AssemblyShow& show) { show.toNext(); }); });
        text_     = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, combineFlags(wxST_NO_AUTORESIZE, wxST_ELLIPSIZE_END));
        clock_    = new wxStaticText(this, wxID_ANY, "0:00 / 0:00");

        wxArrayString speeds;
        for (const double speed : kSpeeds)
            speeds.Add(wxString::Format("%g", speed) + wxString::FromUTF8("\u00D7"));
        speed_ = new wxChoice(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, speeds);
        speed_->SetToolTip(tr("assembly.speed"));
        speed_->SetSelection(kUsual);
        speed_->Bind(wxEVT_CHOICE, [this](wxCommandEvent& event) { actions_.change([times = kSpeeds.at(static_cast<std::size_t>(event.GetSelection()))](AssemblyShow& show) { show.setSpeed(times); }); });
        loop_ = new wxToggleButton(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        loop_->SetBitmap(icons::MakeIcon(icons::loopSvg, kIcon));
        loop_->SetToolTip(tr("assembly.loop"));
        loop_->Bind(wxEVT_TOGGLEBUTTON, [this](wxCommandEvent& event) { actions_.change([on = event.IsChecked()](AssemblyShow& show) { show.setLooping(on); }); });
        close_ = addButton(icons::closeSvg, "assembly.close", [this] { actions_.close(); });

        timeline_ = new widgets::Timeline(this, {.seek     = [this](double time) { actions_.change([time](AssemblyShow& show) { show.seek(time); }); },
                                                 .step     = [this](bool forward) { actions_.change([forward](AssemblyShow& show) { forward ? show.toNext() : show.toPrevious(); }); },
                                                 .playStop = [this] { playOrStop(); }});
        timeline_->SetName(tr("assembly.timeline"));

        const int gap = FromDIP(kGap);
        auto*     top = new wxBoxSizer(wxHORIZONTAL);
        for (auto* button : {previous_, play_, next_})
            top->Add(button, 0, combineFlags(wxALIGN_CENTER_VERTICAL, wxRIGHT), gap / 2);
        top->Add(text_, 1, combineFlags(wxALIGN_CENTER_VERTICAL, wxLEFT, wxRIGHT), gap);
        top->Add(clock_, 0, combineFlags(wxALIGN_CENTER_VERTICAL, wxRIGHT), gap);
        top->Add(speed_, 0, combineFlags(wxALIGN_CENTER_VERTICAL, wxRIGHT), gap / 2);
        top->Add(loop_, 0, combineFlags(wxALIGN_CENTER_VERTICAL, wxRIGHT), gap / 2);
        top->Add(close_, 0, wxALIGN_CENTER_VERTICAL);
        auto* root = new wxBoxSizer(wxVERTICAL);
        root->Add(top, 0, combineFlags(wxEXPAND, wxLEFT, wxRIGHT, wxTOP), gap);
        root->Add(timeline_, 0, combineFlags(wxEXPAND, wxALL), gap);
        SetSizer(root);
        Hide();
    }

    wxButton* AssemblyBar::addButton(const char* icon, const char* label, std::function<void()> onClicked)
    {
        auto* button = new wxButton(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        button->SetBitmap(icons::MakeIcon(icon, kIcon));
        button->SetToolTip(tr(label));
        button->Bind(wxEVT_BUTTON, [onClicked = std::move(onClicked)](wxCommandEvent&) { onClicked(); });
        return button;
    }

    void AssemblyBar::playOrStop()
    {
        actions_.change([](AssemblyShow& show) { show.isPlaying() ? show.pause() : show.play(); });
    }

    void AssemblyBar::begin(const AssemblyShow& show)
    {
        std::vector<double> marks(show.steps().size());
        std::ranges::transform(show.steps(), marks.begin(), &AssemblyShow::Step::over);
        marks.pop_back(); // the last one is nearly the end
        timeline_->SetSpan(show.duration(), std::move(marks));
        speed_->SetSelection(kUsual);
        loop_->SetValue(show.isLooping());
    }

    void AssemblyBar::Follow()
    {
        const auto* show = actions_.show();
        if (const bool isOn = show != nullptr; isOn != IsShown())
        {
            if (isOn)
                begin(*show);
            Show(isOn);
            GetParent()->Layout();
        }
        if (show == nullptr)
            return;
        timeline_->SetTime(show->time());
        setText(text_, describe(*show));
        setText(clock_, clock(show->time()) + " / " + clock(show->duration()));
        if (show->isPlaying() != isPlaying_)
        {
            isPlaying_ = show->isPlaying();
            play_->SetBitmap(icons::MakeIcon(isPlaying_ ? icons::pauseSvg : icons::playSvg, kIcon));
            play_->SetToolTip(tr(isPlaying_ ? "assembly.pause" : "assembly.play"));
        }
    }
} // namespace ui::panels
