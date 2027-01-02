#include "timeline.hpp"

#include "ui/framework/wx/theme/theme_manager.hpp"

#include <algorithm>
#include <memory>
#include <utility>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>

namespace ui::widgets
{
    namespace
    {
        // DIPs
        constexpr int kHeight = 22;
        constexpr int kWidth  = 160;
        constexpr int kLine   = 6;
        constexpr int kKnob   = 7;
        constexpr int kDense  = 5; // marks closer than that are not told apart: none is drawn
    } // namespace

    Timeline::Timeline(wxWindow* parent, Actions actions)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxWANTS_CHARS)
        , actions_(std::move(actions))
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetCursor(wxCursor(wxCURSOR_HAND));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { onPaint(); });
        Bind(wxEVT_KEY_DOWN, &Timeline::onKey, this);
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& event) {
            SetFocus();
            if (!HasCapture())
                CaptureMouse();
            drag(event.GetX());
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& event) {
            if (HasCapture())
                drag(event.GetX());
        });
        Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) {
            if (HasCapture())
                ReleaseMouse();
        });
        Bind(wxEVT_MOUSE_CAPTURE_LOST, [](wxMouseCaptureLostEvent&) { }); // nothing is under way: it is where it was dragged
        const auto hover = [this](bool isOn) {
            return [this, isOn](wxMouseEvent& event) {
                isHovered_ = isOn;
                Refresh();
                event.Skip();
            };
        };
        Bind(wxEVT_ENTER_WINDOW, hover(true));
        Bind(wxEVT_LEAVE_WINDOW, hover(false));
        const auto redraw = [this](wxEvent& event) {
            Refresh();
            event.Skip();
        };
        Bind(wxEVT_SIZE, redraw);
        Bind(wxEVT_SET_FOCUS, redraw);
        Bind(wxEVT_KILL_FOCUS, redraw);
    }

    wxSize Timeline::DoGetBestClientSize() const
    {
        return FromDIP(wxSize(kWidth, kHeight));
    }

    void Timeline::SetSpan(double duration, std::vector<double> marks)
    {
        duration_ = std::max(duration, 0.0);
        marks_    = std::move(marks);
        SetTime(time_);
        Refresh();
    }

    void Timeline::SetTime(double time)
    {
        const double at = std::clamp(time, 0.0, duration_);
        if (at == time_)
            return;
        time_ = at;
        Refresh();
    }

    double Timeline::GetTime() const noexcept
    {
        return time_;
    }

    double Timeline::inset() const
    {
        return FromDIP(kKnob + 2);
    }

    double Timeline::placeOf(double time) const
    {
        const double length = std::max(GetClientSize().x - 2.0 * inset(), 1.0);
        return inset() + (duration_ > 0.0 ? time / duration_ : 0.0) * length;
    }

    void Timeline::tell(double time)
    {
        SetTime(time);
        if (actions_.seek)
            actions_.seek(time_);
    }

    void Timeline::drag(int x)
    {
        const double length = std::max(GetClientSize().x - 2.0 * inset(), 1.0);
        tell((x - inset()) / length * duration_);
    }

    void Timeline::onKey(wxKeyEvent& event)
    {
        const auto step = [this](bool forward) {
            if (actions_.step)
                actions_.step(forward);
        };
        switch (event.GetKeyCode())
        {
            case WXK_LEFT:
            case WXK_DOWN:
                tell(time_ - 1.0);
                break;
            case WXK_RIGHT:
            case WXK_UP:
                tell(time_ + 1.0);
                break;
            case WXK_HOME:
                tell(0.0);
                break;
            case WXK_END:
                tell(duration_);
                break;
            case WXK_PAGEUP:
                step(false);
                break;
            case WXK_PAGEDOWN:
                step(true);
                break;
            case WXK_SPACE:
                if (actions_.playStop)
                    actions_.playStop();
                break;
            case WXK_TAB:
                Navigate(event.ShiftDown() ? wxNavigationKeyEvent::IsBackward : wxNavigationKeyEvent::IsForward);
                break;
            default:
                event.Skip();
        }
    }

    void Timeline::onPaint()
    {
        const auto&           palette = framework::wx::theme::ThemeManager::get().palette();
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(GetBackgroundColour()));
        dc.Clear();
        const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
        if (!gc)
            return;
        const double line   = FromDIP(kLine);
        const double knob   = FromDIP(kKnob);
        const double middle = GetClientSize().y / 2.0;
        const double from   = placeOf(0.0);
        const double to     = placeOf(duration_);
        const double at     = placeOf(time_);
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(palette.border));
        gc->DrawRoundedRectangle(from, middle - line / 2.0, to - from, line, line / 2.0);
        gc->SetBrush(wxBrush(palette.accent));
        gc->DrawRoundedRectangle(from, middle - line / 2.0, std::max(at - from, line), line, line / 2.0);

        // A gap in the line where a step is over.
        const double gap = FromDIP(2);
        if (!marks_.empty() && (to - from) / static_cast<double>(marks_.size()) >= FromDIP(kDense))
        {
            gc->SetBrush(wxBrush(GetBackgroundColour()));
            for (const double mark : marks_)
                gc->DrawRectangle(placeOf(mark) - gap / 2.0, middle - line / 2.0, gap, line);
        }

        gc->SetBrush(wxBrush(palette.accent));
        if (HasFocus() || isHovered_)
        {
            gc->SetPen(wxPen(palette.accentSoft, FromDIP(3)));
            gc->DrawEllipse(at - knob - gap / 2.0, middle - knob - gap / 2.0, 2.0 * knob + gap, 2.0 * knob + gap);
        }
        else
            gc->DrawEllipse(at - knob, middle - knob, 2.0 * knob, 2.0 * knob);
    }
} // namespace ui::widgets
