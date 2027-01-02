#include "control_painter.hpp"

#include <algorithm>
#include <memory>
#include <wx/anybutton.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/combobox.h>
#include <wx/control.h>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/image.h>
#include <wx/listbox.h>
#include <wx/listctrl.h>
#include <wx/panel.h>
#include <wx/spinbutt.h>
#include <wx/textctrl.h>
#include <wx/tglbtn.h>
#include <wx/utils.h>
#include <wx/window.h>
#if defined(__WXMSW__)
#include <wx/msw/wrapcctl.h>
#include <wx/msw/wrapwin.h>
#endif

namespace ui::framework::wx::theme
{
    namespace
    {
        constexpr int kCardCorner = 10; // DIPs, of a card

        const Palette& palette()
        {
            return ThemeManager::get().palette();
        }

        // A box with round corners that fills area, and its outline.
        void drawBox(wxGraphicsContext& gc, const wxRect& area, double corner, const wxColour& fill, const wxColour& outline)
        {
            gc.EnableOffset(false); // wxWidgets would add half a pixel to the one below: the far edges would be cut off
            gc.SetBrush(wxBrush(fill));
            gc.SetPen(wxPen(outline));
            gc.DrawRoundedRectangle(area.x + 0.5, area.y + 0.5, area.width - 1.0, area.height - 1.0, corner);
        }

        void paintCard(wxWindow& card)
        {
            wxBufferedPaintDC dc(&card);
            dc.SetBackground(wxBrush(card.GetParent()->GetBackgroundColour()));
            dc.Clear();
            const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
            if (gc)
                drawBox(*gc, card.GetClientSize(), card.FromDIP(kCardCorner), palette().card, palette().border);
        }

#if defined(__WXMSW__)
        constexpr int kCorner = 7; // DIPs, of a button or a field

        // An icon's shape in another colour.
        wxBitmap tinted(const wxBitmap& icon, const wxColour& colour)
        {
            wxImage image = icon.ConvertToImage();
            if (!image.HasAlpha())
                return icon;
            image.SetRGB(wxRect(image.GetSize()), colour.Red(), colour.Green(), colour.Blue());
            return {image, -1, icon.GetScaleFactor()};
        }

        // Whether the keyboard moves the focus: shown only then, as Windows does.
        bool showsFocus(const wxWindow& window)
        {
            return window.HasFocus() && (::SendMessageW(window.GetHandle(), WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0;
        }

        struct ButtonColours
        {
            wxColour fill;
            wxColour outline;
            wxColour text;
        };

        ButtonColours coloursOf(const wxAnyButton& button, const WindowStyle& style)
        {
            const Palette&    site   = palette();
            const auto* const toggle = dynamic_cast<const wxToggleButton*>(&button);
            ButtonColours     colours{site.raised, site.border, site.text};
            if (style.role == Role::Primary)
                colours = {site.accent, site.accent, site.onAccent};
            else if (toggle != nullptr && toggle->GetValue())
                colours = {site.accentSoft, site.accent, site.accentText};
            if (button.UseForegroundColour())
                colours.text = button.GetForegroundColour();

            const wxColour behind = button.GetParent()->GetBackgroundColour();
            if (!button.IsThisEnabled() || !button.IsEnabled())
                return {blend(behind, colours.fill, 0.5), blend(behind, colours.outline, 0.5), blend(behind, colours.text, 0.4)};
            if (style.isDown)
                colours.fill = blend(colours.fill, site.window, 0.25);
            else if (style.isHot)
            {
                colours.fill    = style.role == Role::Primary ? blend(colours.fill, *wxWHITE, 0.15) : blend(colours.fill, site.hovered, 0.7);
                colours.outline = blend(colours.outline, site.accent, 0.5);
            }
            return colours;
        }

        void paintButton(wxAnyButton& button, const WindowStyle& style)
        {
            wxBufferedPaintDC dc(&button);
            const wxSize      size    = button.GetClientSize();
            const auto        colours = coloursOf(button, style);
            dc.SetBackground(wxBrush(button.GetParent()->GetBackgroundColour()));
            dc.Clear();
            if (const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc)); gc)
            {
                drawBox(*gc, size, button.FromDIP(kCorner), colours.fill, colours.outline);
                if (showsFocus(button))
                    drawBox(*gc, wxRect(size).Deflate(button.FromDIP(2)), button.FromDIP(kCorner - 2), colours.fill, palette().accent);
            }

            const wxString label = button.GetLabelText();
            const wxBitmap icon  = button.GetBitmap().IsOk() ? tinted(button.GetBitmap(), colours.text) : wxNullBitmap;
            const int      gap   = icon.IsOk() && !label.empty() ? button.FromDIP(4) : 0;
            dc.SetFont(button.GetFont());
            dc.SetTextForeground(colours.text);
            const wxSize text    = label.empty() ? wxSize() : dc.GetTextExtent(label);
            const wxSize picture = icon.IsOk() ? icon.GetLogicalSize() : wxSize();
            if (icon.IsOk() && !label.empty() && size.y >= picture.y + gap + text.y)
            {
                const int top = (size.y - picture.y - gap - text.y) / 2;
                dc.DrawBitmap(icon, (size.x - picture.x) / 2, top, true);
                dc.DrawText(wxControl::Ellipsize(label, dc, wxELLIPSIZE_END, size.x), std::max(0, (size.x - text.x) / 2), top + picture.y + gap);
                return;
            }
            const int left = std::max(0, (size.x - picture.x - gap - text.x) / 2);
            if (icon.IsOk())
                dc.DrawBitmap(icon, left, (size.y - picture.y) / 2, true);
            if (!label.empty())
                dc.DrawText(label, left + picture.x + gap, (size.y - text.y) / 2);
        }

        void paintCheckBox(const wxCheckBox& box, const WindowStyle& style)
        {
            constexpr int     kSide   = 16;
            const Palette&    site    = palette();
            const wxColour    behind  = box.GetParent()->GetBackgroundColour();
            const double      shade   = box.IsEnabled() ? 1.0 : 0.4;
            const bool        checked = box.GetValue();
            const wxSize      size    = box.GetClientSize();
            const int         side    = std::min({box.FromDIP(kSide), size.x, size.y}); // the system may make the control smaller
            const wxRect      square(0, (size.y - side) / 2, side, side);
            wxBufferedPaintDC dc(const_cast<wxCheckBox*>(&box)); // NOLINT(cppcoreguidelines-pro-type-const-cast): a DC wants its window so
            dc.SetBackground(wxBrush(behind));
            dc.Clear();
            if (const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc)); gc)
            {
                const bool isLit = style.isHot || showsFocus(box);
                drawBox(*gc, square, box.FromDIP(4), blend(behind, checked ? site.accent : site.field, shade),
                        blend(behind, checked || isLit ? site.accent : blend(site.border, site.muted, 0.4), shade));
                if (checked)
                {
                    gc->SetPen(wxPen(site.onAccent, box.FromDIP(2)));
                    wxGraphicsPath tick = gc->CreatePath();
                    tick.MoveToPoint(square.x + side * 0.24, square.y + side * 0.52);
                    tick.AddLineToPoint(square.x + side * 0.43, square.y + side * 0.70);
                    tick.AddLineToPoint(square.x + side * 0.76, square.y + side * 0.30);
                    gc->StrokePath(tick);
                }
            }
            dc.SetFont(box.GetFont());
            dc.SetTextForeground(blend(behind, site.text, shade));
            const wxString label = box.GetLabelText();
            if (!label.empty())
                dc.DrawText(wxControl::Ellipsize(label, dc, wxELLIPSIZE_END, std::max(1, size.x - side - box.FromDIP(6))), side + box.FromDIP(6),
                            (size.y - dc.GetTextExtent(label).y) / 2);
        }

        void paintChoice(const wxChoice& choice, const WindowStyle& style)
        {
            constexpr int     kArrow = 4;
            const Palette&    site   = palette();
            const wxColour    behind = choice.GetParent()->GetBackgroundColour();
            const double      shade  = choice.IsEnabled() ? 1.0 : 0.4;
            const wxSize      size   = choice.GetClientSize();
            const wxColour    ink    = blend(behind, site.text, shade);
            wxBufferedPaintDC dc(const_cast<wxChoice*>(&choice)); // NOLINT(cppcoreguidelines-pro-type-const-cast): a DC wants its window so
            dc.SetBackground(wxBrush(behind));
            dc.Clear();
            const int padding = choice.FromDIP(8);
            const int arrow   = choice.FromDIP(kArrow);
            if (const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc)); gc)
            {
                const bool isLit = choice.IsEnabled() && (style.isHot || choice.HasFocus());
                drawBox(*gc, size, choice.FromDIP(kCorner), blend(behind, site.field, shade), isLit ? blend(site.border, site.accent, 0.7) : blend(behind, site.border, shade));
                gc->SetPen(wxPen(blend(behind, site.accentText, shade), choice.FromDIP(2)));
                const double   right = size.x - padding;
                const double   mid   = size.y / 2.0;
                wxGraphicsPath path  = gc->CreatePath();
                path.MoveToPoint(right - 2.0 * arrow, mid - arrow / 2.0);
                path.AddLineToPoint(right - arrow, mid + arrow / 2.0);
                path.AddLineToPoint(right, mid - arrow / 2.0);
                gc->StrokePath(path);
            }
            const wxString shown = choice.GetStringSelection();
            dc.SetFont(choice.GetFont());
            dc.SetTextForeground(ink);
            if (!shown.empty())
                dc.DrawText(wxControl::Ellipsize(shown, dc, wxELLIPSIZE_END, std::max(1, size.x - 3 * padding - 2 * arrow)), padding,
                            (size.y - dc.GetTextExtent(shown).y) / 2);
        }

        // The arrows beside a number, one above the other.
        void paintSpinButton(wxSpinButton& button, const WindowStyle& style)
        {
            const Palette&    site   = palette();
            const wxSize      size   = button.GetClientSize();
            const wxColour    behind = button.GetParent()->GetBackgroundColour();
            const double      shade  = button.IsEnabled() ? 1.0 : 0.4;
            const int         mouse  = button.ScreenToClient(wxGetMousePosition()).y;
            wxBufferedPaintDC dc(&button);
            dc.SetBackground(wxBrush(behind));
            dc.Clear();
            const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
            if (!gc)
                return;
            drawBox(*gc, size, button.FromDIP(4), blend(behind, site.raised, shade), blend(behind, site.border, shade));
            const double half = size.y / 2.0;
            const double wide = button.FromDIP(3);
            for (const bool isUp : {true, false})
            {
                const bool isLit = button.IsEnabled() && style.isHot && (mouse < half) == isUp;
                gc->SetPen(wxPen(blend(behind, isLit ? site.accentText : site.text, shade), button.FromDIP(1) + 1));
                const double   middle = isUp ? half * 0.55 : half * 1.45;
                const double   rise   = (isUp ? 0.5 : -0.5) * wide;
                wxGraphicsPath path   = gc->CreatePath();
                path.MoveToPoint(size.x / 2.0 - wide, middle + rise);
                path.AddLineToPoint(size.x / 2.0, middle - rise);
                path.AddLineToPoint(size.x / 2.0 + wide, middle + rise);
                gc->StrokePath(path);
            }
        }

        // Draws the frame of a field or a list, which the system would in its own colours.
        LRESULT CALLBACK frameProc(HWND handle, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR /*data*/)
        {
            if (message == WM_NCDESTROY)
                ::RemoveWindowSubclass(handle, frameProc, id);
            const LRESULT result = ::DefSubclassProc(handle, message, wParam, lParam);
            if (message != WM_NCPAINT && message != WM_SETFOCUS && message != WM_KILLFOCUS && message != WM_ENABLE)
                return result;
            RECT whole{};
            RECT inside{};
            ::GetWindowRect(handle, &whole);
            ::GetClientRect(handle, &inside);
            if (whole.right - whole.left == inside.right) // no frame
                return result;
            const Palette& site    = palette();
            auto* const    dc      = ::GetWindowDC(handle);
            const wxBrush  outline = ::GetFocus() == handle ? blend(site.border, site.accent, 0.7) : site.border;
            const wxBrush  inner   = site.field;
            RECT           frame{0, 0, whole.right - whole.left, whole.bottom - whole.top};
            ::FrameRect(dc, &frame, static_cast<HBRUSH>(outline.GetResourceHandle()));
            if (frame.right - inside.right >= 4)
            {
                ::InflateRect(&frame, -1, -1);
                ::FrameRect(dc, &frame, static_cast<HBRUSH>(inner.GetResourceHandle()));
            }
            ::ReleaseDC(handle, dc);
            return result;
        }

        // Redraws a control when the mouse comes, goes or presses, which a style tells of.
        void followMouse(wxWindow& window, WindowStyle& style)
        {
            const auto set = [&window, &style](bool WindowStyle::* what, bool value) {
                return [&window, &style, what, value](wxMouseEvent& event) {
                    style.*what = value;
                    window.Refresh();
                    event.Skip();
                };
            };
            window.Bind(wxEVT_ENTER_WINDOW, set(&WindowStyle::isHot, true));
            window.Bind(wxEVT_LEAVE_WINDOW, set(&WindowStyle::isHot, false));
            window.Bind(wxEVT_LEFT_DOWN, set(&WindowStyle::isDown, true));
            window.Bind(wxEVT_LEFT_UP, set(&WindowStyle::isDown, false));
            window.Bind(wxEVT_MOUSE_CAPTURE_LOST, [&window, &style](wxMouseCaptureLostEvent& event) {
                style.isDown = false;
                window.Refresh();
                event.Skip();
            });
            const auto redraw = [&window](wxFocusEvent& event) {
                window.Refresh();
                event.Skip();
            };
            window.Bind(wxEVT_SET_FOCUS, redraw);
            window.Bind(wxEVT_KILL_FOCUS, redraw);
            window.Bind(wxEVT_MOTION, [&window](wxMouseEvent& event) {
                if (dynamic_cast<const wxSpinButton*>(&window) != nullptr)
                    window.Refresh(); // the other arrow, maybe
                event.Skip();
            });
            window.Bind(wxEVT_ERASE_BACKGROUND, [](wxEraseEvent&) { }); // painted whole: erasing first would flicker
        }

        // Has a control drawn by paint, which takes it and its style.
        template <typename Control, typename Paint>
        bool takeOver(wxWindow& window, WindowStyle& style, Paint paint)
        {
            auto* const control = dynamic_cast<Control*>(&window);
            if (control == nullptr)
                return false;
            window.Bind(wxEVT_PAINT, [control, &style, paint](wxPaintEvent&) { paint(*control, style); });
            followMouse(window, style);
            return true;
        }
#endif
    } // namespace

    WindowStyle& styleOf(wxWindow& window)
    {
        if (auto* const known = dynamic_cast<WindowStyle*>(window.GetClientObject()); known != nullptr)
            return *known;
        auto* const style = new WindowStyle(); // the window's
        window.SetClientObject(style);
        return *style;
    }

    void paintOver(wxWindow& window)
    {
        WindowStyle& style = styleOf(window);
        if (style.isPainted)
            return;
        if (style.role == Role::Card)
        {
            window.SetBackgroundStyle(wxBG_STYLE_PAINT);
            window.Bind(wxEVT_PAINT, [&window](wxPaintEvent&) { paintCard(window); });
            window.Bind(wxEVT_SIZE, [&window](wxSizeEvent& event) {
                window.Refresh(); // its corners move
                event.Skip();
            });
            style.isPainted = true;
            return;
        }
#if defined(__WXMSW__)
        const auto* const combo = dynamic_cast<const wxComboBox*>(&window);
        if (combo != nullptr && !combo->HasFlag(wxCB_READONLY))
            return; // one types in it
        if (dynamic_cast<const wxTextCtrl*>(&window) != nullptr || dynamic_cast<const wxListBox*>(&window) != nullptr || dynamic_cast<const wxListCtrl*>(&window) != nullptr)
        {
            style.isPainted = ::SetWindowSubclass(window.GetHandle(), frameProc, 1, 0) != 0;
            return;
        }
        style.isPainted = takeOver<wxSpinButton>(window, style, paintSpinButton) || takeOver<wxAnyButton>(window, style, paintButton) || takeOver<wxCheckBox>(window, style, paintCheckBox) ||
                          takeOver<wxChoice>(window, style, paintChoice);
#endif
    }
} // namespace ui::framework::wx::theme
