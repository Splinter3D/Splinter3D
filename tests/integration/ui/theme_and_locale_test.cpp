#include "platform/locale/locale_manager.hpp"
#include "platform/settings/settings_registry.hpp"
#include "support/wx_helpers.hpp"
#include "ui/dialogs/dialogs.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cmath>
#include <string>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/dcmemory.h>
#include <wx/image.h>
#include <wx/panel.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/tglbtn.h>
#if defined(__WXMSW__)
#include <wx/msw/private.h>
#endif

using tests::support::ScopedFrame;
using ui::framework::wx::theme::Mode;
using ui::framework::wx::theme::paletteOf;
using ui::framework::wx::theme::Role;
using ui::framework::wx::theme::ThemeManager;

namespace
{
    // ThemeManager is application-wide: restore its defaults after each test.
    struct ThemeFixture
    {
        ThemeFixture()
            : frame(nullptr, wxID_ANY, "Theme test")
            , panel(new wxPanel(frame.get()))
            , button(new wxButton(panel, wxID_ANY, "OK"))
            , field(new wxTextCtrl(panel, wxID_ANY))
        { }

        ~ThemeFixture()
        {
            ThemeManager::get().setDark(false);
            ThemeManager::get().setFontSize(11);
        }

        ScopedFrame<> frame;
        wxPanel*      panel;
        wxButton*     button;
        wxTextCtrl*   field;
    };
} // namespace

TEST_CASE_METHOD(ThemeFixture, "ThemeManager: a look colours the whole window tree", "[integration][ui][theme]")
{
    auto& theme = ThemeManager::get();
    for (const auto mode : {Mode::Dark, Mode::Light})
    {
        INFO((mode == Mode::Dark ? "dark" : "light"));
        const auto& palette = paletteOf(mode);
        theme.setDark(mode == Mode::Dark);
        REQUIRE(theme.isDark() == (mode == Mode::Dark));
        CHECK(&theme.palette() == &palette);

        theme.apply(frame.get());

        CHECK(frame->GetBackgroundColour() == palette.window);
        CHECK(panel->GetBackgroundColour() == palette.window);
        CHECK(panel->GetForegroundColour() == palette.text);
        CHECK(field->GetBackgroundColour() == palette.field);
        CHECK(field->GetForegroundColour() == palette.text);
#if !defined(__WXMSW__) // there, the app draws it
        CHECK(button->GetBackgroundColour() == palette.raised);
#endif
    }
}

TEST_CASE_METHOD(ThemeFixture, "ThemeManager: roles change how windows look", "[integration][ui][theme]")
{
    auto& theme = ThemeManager::get();
    theme.setDark(true);
    auto*      card  = new wxPanel(panel);
    auto*      hint  = new wxStaticText(card, wxID_ANY, "hint");
    auto*      title = new wxStaticText(card, wxID_ANY, "title");
    const auto plain = title->GetFont();
    ThemeManager::setRole(card, Role::Card);
    ThemeManager::setRole(hint, Role::Muted);
    ThemeManager::setRole(title, Role::Heading);
    ThemeManager::setRole(button, Role::Primary);

    theme.apply(frame.get());

    CHECK(ThemeManager::roleOf(card) == Role::Card);
    CHECK(ThemeManager::roleOf(panel) == Role::Plain);
    CHECK(card->GetBackgroundColour() == theme.palette().card);
    CHECK(hint->GetBackgroundColour() == theme.palette().card); // as what it is on
    CHECK(hint->GetForegroundColour() == theme.palette().muted);
    CHECK(title->GetFont().GetFractionalPointSize() > plain.GetFractionalPointSize());

    // Drawn as they are shown, in every state.
    button->SetMinSize(wxSize(80, 40));
    new wxCheckBox(card, wxID_ANY, "check");
    (new wxToggleButton(card, wxID_ANY, "on"))->SetValue(true);
    (new wxChoice(card, wxID_ANY))->Append("choice");
    (new wxButton(card, wxID_ANY, "off"))->Disable();
    theme.apply(frame.get());
    theme.apply(frame.get()); // again: nothing is taken over twice
    frame->Show();
    tests::support::pumpEvents();
    SUCCEED();
}

#if defined(__WXMSW__) // elsewhere, the system draws it
TEST_CASE_METHOD(ThemeFixture, "ThemeManager: the whole square of a check box is seen", "[integration][ui][theme]")
{
    auto& theme = ThemeManager::get();
    theme.setDark(true);
    auto* box = new wxCheckBox(panel, wxID_ANY, "check");
    box->SetValue(true); // filled: its edges stand out
    theme.apply(frame.get());
    const int height = GENERATE(13, 15, 16, 24); // 15 is what Windows makes it
    CAPTURE(height);
    box->SetSize(0, 60, 80, height); // clear of the other controls
    frame->Show();
    tests::support::pumpEvents();

    wxBitmap picture(frame->GetSize(), 24); // the whole window: Windows draws no control alone
    {
        wxMemoryDC dc(picture);
        REQUIRE(::PrintWindow(static_cast<HWND>(frame->GetHWND()), static_cast<HDC>(dc.GetHDC()), 0) != 0);
    }
    const wxImage image    = picture.ConvertToImage().GetSubImage(wxRect(box->GetScreenPosition() - frame->GetScreenPosition(), box->GetSize()));
    const auto    isFilled = [&](int x, int y) { return image.GetRed(x, y) > (theme.palette().window.Red() + theme.palette().accent.Red()) / 2; };
    int           top      = height;
    int           bottom   = -1;
    for (int y = 0; y < height; ++y)
        if (isFilled(6, y)) // past the round corners
        {
            top    = std::min(top, y);
            bottom = y;
        }
    CHECK(bottom - top + 1 == std::min(height, 16));
    // Its corners are round, the lower ones too: none was cut off.
    CHECK_FALSE(isFilled(0, top));
    CHECK_FALSE(isFilled(0, bottom));
}
#endif

TEST_CASE_METHOD(ThemeFixture, "ThemeManager: the setting says which look", "[integration][ui][theme]")
{
    auto&             registry = platform::settings::SettingsRegistry::getInstance();
    auto&             theme    = ThemeManager::get();
    const std::string before   = registry.get(ui::framework::wx::theme::kThemeSetting);
    registry.set(ui::framework::wx::theme::kThemeSetting, "light");
    theme.setDark(false);
    CHECK(theme.isAsSet());
    theme.setDark(true);
    CHECK_FALSE(theme.isAsSet());
    registry.set(ui::framework::wx::theme::kThemeSetting, "dark");
    CHECK(theme.isAsSet());
    registry.set(ui::framework::wx::theme::kThemeSetting, before);
}

TEST_CASE("Palette: what is written can be read", "[integration][ui][theme]")
{
    // WCAG's contrast ratio: at least 4.5 for text.
    const auto luminance = [](const wxColour& colour) {
        const auto linear = [](unsigned char c) {
            const double s = c / 255.0;
            return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(colour.Red()) + 0.7152 * linear(colour.Green()) + 0.0722 * linear(colour.Blue());
    };
    const auto contrast = [&](const wxColour& a, const wxColour& b) {
        const auto [dim, bright] = std::minmax({luminance(a), luminance(b)});
        return (bright + 0.05) / (dim + 0.05);
    };
    for (const auto mode : {Mode::Dark, Mode::Light})
    {
        const auto& palette = paletteOf(mode);
        for (const auto* behind : {&palette.window, &palette.bar, &palette.card, &palette.field, &palette.raised, &palette.hovered})
        {
            CHECK(contrast(palette.text, *behind) >= 4.5);
            CHECK(contrast(palette.muted, *behind) >= 4.5);
            CHECK(contrast(palette.accentText, *behind) >= 4.5);
            CHECK(contrast(palette.error, *behind) >= 4.5);
        }
        CHECK(contrast(palette.onAccent, palette.accent) >= 4.5);
        CHECK(contrast(palette.accentText, palette.accentSoft) >= 4.5);
    }
}

TEST_CASE_METHOD(ThemeFixture, "ThemeManager: font size applies recursively", "[integration][ui][theme]")
{
    auto& theme = ThemeManager::get();
    theme.setFontSize(17);
    CHECK(theme.getFontSize() == 17);

    ThemeManager::applyFontSize(frame.get(), 17);

    CHECK(panel->GetFont().GetPointSize() == 17);
    CHECK(button->GetFont().GetPointSize() == 17);
}

TEST_CASE("ThemeManager: null windows are ignored", "[integration][ui][theme]")
{
    ThemeManager::get().apply(nullptr);
    ThemeManager::applyFontSize(nullptr, 12);
    SUCCEED();
}

TEST_CASE("tr(): translates through the application-wide LocaleManager as UTF-8", "[integration][ui][locale]")
{
    auto& locale = platform::locale::LocaleManager::get();
    locale.init(SPLINTER3D_TEST_LOCALE_DIR);
    locale.setLanguage("fr");

    CHECK(ui::framework::wx::locale::tr("quit") == "Quitter");
    CHECK(ui::framework::wx::locale::tr("settings.title") == wxString::FromUTF8("Param\xC3\xA8tres"));
    CHECK(ui::framework::wx::locale::tr("no.such.key") == "no.such.key");

    locale.setLanguage("en");
}

TEST_CASE("dialogs::progress runs every step", "[integration][ui][dialogs]")
{
    ScopedFrame<>    frame(nullptr, wxID_ANY, "Progress test");
    std::vector<int> steps;

    ui::dialogs::progress(frame.get(), "Working", 3, [&steps](wxProgressDialog& dialog, int step) {
        steps.push_back(step);
        dialog.Update(step);
    });

    CHECK(steps == std::vector<int>{0, 1, 2, 3});
}
