#include "paint_panel.hpp"

#include "ui/dialogs/dialogs.hpp"
#include "ui/framework/wx/flags/flags.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"
#include "ui/icons/Icons.hpp"

#include <algorithm>
#include <memory>
#include <utility>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/tglbtn.h>
#include <wx/wrapsizer.h>

using application::service::kPaintColours;
using application::service::PaintReach;
using application::service::Rgb;
using ui::framework::wx::locale::tr;

namespace ui::toolbars
{
    namespace
    {
        constexpr int    kSwatchSide = 26; // DIPs
        constexpr int    kFieldWidth = 84;
        constexpr double kThinnest   = 0.2; // mm
        constexpr double kWidest     = 1000.0;

        wxColour toColour(const Rgb& rgb)
        {
            return {rgb.red, rgb.green, rgb.blue};
        }
    } // namespace

    // A colour to pick, drawn as a disc; a ring around the one picked.
    class Swatch final : public wxWindow
    {
      public:
        Swatch(wxWindow* parent, const Rgb& colour, std::function<void()> onPicked)
            : wxWindow(parent, wxID_ANY, wxDefaultPosition, parent->FromDIP(wxSize(kSwatchSide, kSwatchSide)), wxTAB_TRAVERSAL | wxWANTS_CHARS)
            , colour_(colour)
            , on_picked_(std::move(onPicked))
        {
            const wxString name = wxString::FromUTF8(application::service::hexOf(colour));
            SetName(name);
            SetToolTip(name);
            SetBackgroundStyle(wxBG_STYLE_PAINT);
            SetCursor(wxCursor(wxCURSOR_HAND));
            Bind(wxEVT_PAINT, [this](wxPaintEvent&) { onPaint(); });
            Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) { on_picked_(); });
            Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& event) {
                if (event.GetKeyCode() == WXK_SPACE || event.GetKeyCode() == WXK_RETURN)
                    on_picked_();
                else
                    event.Skip(event.GetKeyCode() != WXK_TAB || !Navigate(event.ShiftDown() ? wxNavigationKeyEvent::IsBackward : wxNavigationKeyEvent::IsForward));
            });
            const auto redraw = [this](wxFocusEvent& event) {
                Refresh();
                event.Skip();
            };
            Bind(wxEVT_SET_FOCUS, redraw);
            Bind(wxEVT_KILL_FOCUS, redraw);
        }

        [[nodiscard]] const Rgb& colour() const noexcept
        {
            return colour_;
        }

        void setPicked(bool picked)
        {
            if (picked == is_picked_)
                return;
            is_picked_ = picked;
            Refresh();
        }

      private:
        void onPaint()
        {
            const auto&           palette = ui::framework::wx::theme::ThemeManager::get().palette();
            wxAutoBufferedPaintDC dc(this);
            dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
            dc.Clear();
            const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
            if (!gc)
                return;
            const double side = GetClientSize().x;
            const double ring = FromDIP(2);
            if (is_picked_ || HasFocus())
            {
                gc->SetPen(wxPen(is_picked_ ? palette.accent : palette.muted, FromDIP(2)));
                gc->SetBrush(*wxTRANSPARENT_BRUSH);
                gc->DrawEllipse(ring / 2, ring / 2, side - ring, side - ring);
            }
            const double inset = 2.5 * ring;
            gc->SetPen(wxPen(palette.border));
            gc->SetBrush(wxBrush(toColour(colour_)));
            gc->DrawEllipse(inset, inset, side - 2 * inset, side - 2 * inset);
        }

        Rgb                   colour_;
        std::function<void()> on_picked_;
        bool                  is_picked_ = false;
    };

    PaintPanel::PaintPanel(wxWindow* parent)
        : wxPanel(parent, wxID_ANY)
        , row_(new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES))
    {
        for (const auto& colour : kPaintColours)
            addSwatch(colour);

        auto* other = new wxButton(this, wxID_ANY, tr("toolbar.paint.other"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        other->SetToolTip(tr("toolbar.paint.other_tooltip"));
        other->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { askColour(); });
        eraser_ = new wxToggleButton(this, wxID_ANY, tr("toolbar.paint.eraser"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        eraser_->SetToolTip(tr("toolbar.paint.eraser_tooltip"));
        eraser_->Bind(wxEVT_TOGGLEBUTTON, [this](wxCommandEvent& event) { PickColour(event.IsChecked() ? std::nullopt : std::optional(swatches_.front()->colour())); });

        wxArrayString reaches;
        for (const char* reach : {"toolbar.paint.brush", "toolbar.paint.face", "toolbar.paint.model"})
            reaches.Add(tr(reach));
        reach_ = new wxChoice(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, reaches);
        reach_->SetToolTip(tr("toolbar.paint.reach_tooltip"));
        reach_->Bind(wxEVT_CHOICE, [this](wxCommandEvent& event) { PickReach(static_cast<PaintReach>(event.GetSelection())); });

        diameter_ = new wxSpinCtrlDouble(this, wxID_ANY, "", wxDefaultPosition, wxSize(FromDIP(kFieldWidth), -1), wxSP_ARROW_KEYS, kThinnest, kWidest,
                                         tool_.diameter, 1.0);
        diameter_->SetDigits(1);
        diameter_->SetToolTip(tr("toolbar.paint.diameter_tooltip"));
        diameter_->Bind(wxEVT_SPINCTRLDOUBLE, [this](wxSpinDoubleEvent&) {
            tool_.diameter = diameter_->GetValue();
            changed();
        });

        clear_ = new wxButton(this, wxID_ANY, tr("toolbar.paint.clear"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        clear_->SetToolTip(tr("toolbar.paint.clear_tooltip"));
        clear_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (on_cleared_)
                on_cleared_();
        });

        auto*      tools = new wxBoxSizer(wxHORIZONTAL);
        const auto add   = [&](wxWindow* window, int gap) { tools->Add(window, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(gap)); };
        add(other, 6);
        add(eraser_, 20);
        add(reach_, 10);
        add(new wxStaticText(this, wxID_ANY, tr("toolbar.paint.diameter")), 4);
        add(diameter_, 4);
        add(new wxStaticText(this, wxID_ANY, "mm"), 20);
        add(clear_, 0);

        auto* layout = new wxBoxSizer(wxHORIZONTAL);
        layout->Add(row_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(10));
        layout->Add(tools, 0, wxALL, FromDIP(10));
        SetSizer(layout);
        showTool();
    }

    void PaintPanel::SetOnChanged(std::function<void()> callback)
    {
        on_changed_ = std::move(callback);
    }

    void PaintPanel::SetOnCleared(std::function<void()> callback)
    {
        on_cleared_ = std::move(callback);
    }

    std::vector<Rgb> PaintPanel::GetColours() const
    {
        std::vector<Rgb> colours(swatches_.size());
        std::ranges::transform(swatches_, colours.begin(), [](const Swatch* swatch) { return swatch->colour(); });
        return colours;
    }

    void PaintPanel::addSwatch(const Rgb& colour)
    {
        auto* swatch = new Swatch(this, colour, [this, colour] { PickColour(colour); });
        row_->Add(swatch, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(2));
        swatches_.push_back(swatch);
    }

    void PaintPanel::PickColour(const std::optional<Rgb>& colour)
    {
        if (colour && std::ranges::none_of(swatches_, [&](const Swatch* swatch) { return swatch->colour() == *colour; }))
        {
            addSwatch(*colour);
            if (wxWindow* const toolbar = GetParent(); toolbar != nullptr && toolbar->GetParent() != nullptr)
                toolbar->GetParent()->Layout();
        }
        tool_.colour = colour;
        changed();
    }

    void PaintPanel::PickReach(PaintReach reach)
    {
        tool_.reach = reach;
        changed();
    }

    void PaintPanel::askColour()
    {
        const wxColour start  = tool_.colour ? toColour(*tool_.colour) : *wxWHITE;
        const auto     picked = ui::dialogs::pickColor(this, start);
        if (picked)
            PickColour(Rgb{picked->Red(), picked->Green(), picked->Blue()});
    }

    void PaintPanel::showTool()
    {
        for (auto* swatch : swatches_)
            swatch->setPicked(tool_.colour == swatch->colour());
        eraser_->SetValue(!tool_.colour);
        eraser_->Refresh();
        reach_->SetSelection(static_cast<int>(tool_.reach));
        diameter_->Enable(tool_.reach == PaintReach::Brush);
    }

    void PaintPanel::changed()
    {
        showTool();
        if (on_changed_)
            on_changed_();
    }
} // namespace ui::toolbars
