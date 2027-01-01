#include "stage_bar.hpp"

#include "ui/framework/wx/theme/theme_manager.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>

namespace ui::widgets
{
    namespace
    {
        constexpr int    kHeight  = 8; // DIPs
        constexpr int    kWidth   = 120;
        constexpr int    kBetween = 3;
        constexpr double kCatchUp = 6.0; // how fast what is shown follows, per second
        constexpr double kGleam   = 1.3; // seconds from one end of a stage to the other
    } // namespace

    StageBar::StageBar(wxWindow* parent, const std::array<double, kStages>& ends)
        : wxWindow(parent, wxID_ANY)
        , ends_(ends)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { onPaint(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& event) {
            Refresh();
            event.Skip();
        });
    }

    wxSize StageBar::DoGetBestClientSize() const
    {
        return FromDIP(wxSize(kWidth, kHeight));
    }

    void StageBar::Reset()
    {
        done_  = 0.0;
        shown_ = 0.0;
        time_  = 0.0;
        Refresh();
    }

    void StageBar::SetDone(double done)
    {
        done_ = std::max(done_, std::clamp(done, 0.0, 1.0));
    }

    void StageBar::Advance(double seconds)
    {
        time_ += seconds;
        shown_ += (done_ - shown_) * (1.0 - std::exp(-kCatchUp * seconds));
        if (done_ - shown_ < 1e-3)
            shown_ = done_;
        Refresh();
    }

    double StageBar::GetShown() const noexcept
    {
        return shown_;
    }

    void StageBar::onPaint()
    {
        const auto&           palette = framework::wx::theme::ThemeManager::get().palette();
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(GetBackgroundColour()));
        dc.Clear();
        const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
        if (!gc)
            return;
        const wxSize size    = GetClientSize();
        const double between = FromDIP(kBetween);
        const double length  = size.x - between * static_cast<double>(kStages - 1);
        const double round   = size.y / 2.0;
        double       from    = 0.0;
        double       x       = 0.0;
        gc->SetPen(*wxTRANSPARENT_PEN);
        for (const double end : ends_)
        {
            const double width = length * (end - from);
            const double share = std::clamp((shown_ - from) / (end - from), 0.0, 1.0);
            gc->SetBrush(wxBrush(palette.border));
            gc->DrawRoundedRectangle(x, 0.0, width, size.y, round);
            if (share > 0.0)
            {
                gc->SetBrush(wxBrush(palette.accent));
                gc->DrawRoundedRectangle(x, 0.0, std::max(width * share, 2.0 * round), size.y, round);
            }
            if (shown_ >= from && shown_ < end)
            {
                const double   wide   = std::max(width * 0.35, 4.0 * round);
                const double   middle = x - wide / 2.0 + (width + wide) * std::fmod(time_ / kGleam, 1.0);
                const wxColour clear(255, 255, 255, 0);
                const wxColour bright(255, 255, 255, 120);
                auto           path = gc->CreatePath();
                path.AddRoundedRectangle(x, 0.0, width, size.y, round);
                wxGraphicsGradientStops stops(clear, clear);
                stops.Add(bright, 0.5F);
                gc->SetBrush(gc->CreateLinearGradientBrush(middle - wide / 2.0, 0.0, middle + wide / 2.0, 0.0, stops));
                gc->FillPath(path);
            }
            x += width + between;
            from = end;
        }
    }
} // namespace ui::widgets
