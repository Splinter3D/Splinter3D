#include "wordmark.hpp"

#include "ui/framework/wx/assets/assets.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"

#include <array>
#include <numeric>
#include <wx/dcbuffer.h>
#include <wx/dcclient.h>
#include <wx/image.h>

namespace ui::widgets
{
    namespace
    {
        constexpr int   kLogoSide = 36; // DIPs
        constexpr int   kGap      = 10;
        constexpr float kLarger   = 1.7F; // than the app's text

        struct Letter
        {
            const char* text;
            bool        isOrange;
        };

        // As the website's.
        constexpr std::array<Letter, 10> kName{{{"S", true}, {"p", true}, {"l", true}, {"i", true}, {"n", false}, {"t", true}, {"e", false}, {"r", false}, {"3", true}, {"D", true}}};
    } // namespace

    Wordmark::Wordmark(wxWindow* parent)
        : wxWindow(parent, wxID_ANY)
    {
        SetName("Splinter3D");
        SetFont(GetFont().Bold().Scaled(kLarger));
        const wxImage logo = framework::wx::assets::picture("icons/logo_borderless.png");
        if (const int side = FromDIP(kLogoSide); logo.IsOk())
            logo_ = wxBitmap(logo.Scale(side, side, wxIMAGE_QUALITY_HIGH));
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { onPaint(); });
    }

    wxSize Wordmark::DoGetBestClientSize() const
    {
        wxClientDC dc(const_cast<Wordmark*>(this)); // NOLINT(cppcoreguidelines-pro-type-const-cast): a DC wants its window so
        dc.SetFont(GetFont());
        const int logo = logo_.IsOk() ? FromDIP(kLogoSide + kGap) : 0;
        return {std::accumulate(kName.begin(), kName.end(), logo, [&](int width, const Letter& letter) { return width + dc.GetTextExtent(letter.text).x + FromDIP(1); }), FromDIP(kLogoSide)};
    }

    void Wordmark::onPaint()
    {
        const auto&           palette = framework::wx::theme::ThemeManager::get().palette();
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(GetBackgroundColour()));
        dc.Clear();
        const int height = GetClientSize().y;
        int       x      = 0;
        if (logo_.IsOk())
        {
            dc.DrawBitmap(logo_, 0, (height - logo_.GetHeight()) / 2, true);
            x = FromDIP(kLogoSide + kGap);
        }
        dc.SetFont(GetFont());
        for (const auto& letter : kName)
        {
            dc.SetTextForeground(letter.isOrange ? palette.accent : palette.muted);
            const wxSize size = dc.GetTextExtent(letter.text);
            dc.DrawText(letter.text, x, (height - size.y) / 2);
            x += size.x + FromDIP(1);
        }
    }
} // namespace ui::widgets
