#include "settings_panel.hpp"

#include "ui/framework/wx/flags/flags.hpp"
#include "ui/framework/wx/locale/locale.hpp"
#include "ui/framework/wx/theme/theme_manager.hpp"
#include "ui/widgets/key_bind_button/key_bind_button.hpp"

#include <algorithm>
#include <map>
#include <utility>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/hyperlink.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

using ui::framework::wx::locale::tr;
using ui::framework::wx::theme::Role;
using ui::framework::wx::theme::ThemeManager;

namespace ui::panels
{
    namespace
    {
        constexpr int kWidth      = 340; // DIPs, room for the content beside the scroll bar
        constexpr int kMargin     = 8;
        constexpr int kLabelFloor = 60;                   // a key bind label shrinks (ellipsized) down to this
        constexpr int kTextWidth  = kWidth - 2 * kMargin; // DIPs a line of text can span

        using platform::settings::Kind;
        using platform::settings::Setting;
        using platform::settings::SettingsRegistry;

        // A note's text split around the first web address in it, if any.
        struct NoteParts
        {
            wxString before;
            wxString url; // empty: the note has no address
            wxString after;
        };

        NoteParts splitAtUrl(const wxString& note)
        {
            int start = note.Find("https://");
            if (start == wxNOT_FOUND)
                start = note.Find("http://");
            if (start == wxNOT_FOUND)
                return {note, {}, {}};
            auto end = static_cast<std::size_t>(start);
            while (end < note.length() && !wxIsspace(note[end]))
                ++end;
            while (std::cmp_greater(end, start) && wxString(".,;:)!?").Contains(note[end - 1]))
                --end; // the sentence's punctuation is not part of the address
            NoteParts parts;
            parts.before = note.Left(static_cast<std::size_t>(start)).Trim();
            parts.url    = note.Mid(static_cast<std::size_t>(start), end - static_cast<std::size_t>(start));
            parts.after  = note.Mid(end).Trim(false);
            if (parts.after.length() == 1 && wxString(".,;:)!?").Contains(parts.after))
                parts.after.clear(); // a lone full stop after the link reads as noise
            return parts;
        }

        std::vector<std::string> declaredKeys()
        {
            std::vector<std::string> keys;
            for (const auto& setting : SettingsRegistry::getInstance().settings())
                if (!setting.section.empty())
                    keys.push_back(setting.key);
            return keys;
        }
    } // namespace

    SettingsPanel::SettingsPanel(wxWindow* parent)
        : wxScrolledWindow(parent, wxID_ANY)
    {
        SetMinSize(wxSize(FromDIP(kWidth) + wxSystemSettings::GetMetric(wxSYS_VSCROLL_X, this), -1));
        SetScrollRate(0, 10);
        build();
        Bind(wxEVT_SHOW, [this](wxShowEvent& event) {
            if (event.IsShown())
                RefreshIfChanged();
            event.Skip();
        });
    }

    void SettingsPanel::RefreshIfChanged()
    {
        if (declaredKeys() != built_keys_)
            build();
    }

    void SettingsPanel::build()
    {
        subscriptions_.clear();
        rows_.clear();
        DestroyChildren();
        built_keys_ = declaredKeys();

        auto* root = new wxBoxSizer(wxVERTICAL);
        // Every text wraps to the panel: one wider line would widen the whole
        // panel past the dock and push the controls on the right out of view.
        auto* title = new wxStaticText(this, wxID_ANY, tr("settings.title"));
        ThemeManager::setRole(title, Role::Heading);
        title->Wrap(FromDIP(kTextWidth));
        root->Add(title, 0, wxALL, kMargin);

        // Sections in the order their first setting was declared.
        const auto&              settings = SettingsRegistry::getInstance().settings();
        std::vector<std::string> sections;
        for (const auto& setting : settings)
            if (!setting.section.empty() && std::ranges::find(sections, setting.section) == sections.end())
                sections.push_back(setting.section);

        for (const auto& section : sections)
        {
            auto* heading = new wxStaticText(this, wxID_ANY, tr(section));
            heading->SetFont(heading->GetFont().Bold());
            heading->Wrap(FromDIP(kTextWidth));
            root->Add(heading, 0, ui::framework::wx::combineFlags(wxLEFT, wxRIGHT, wxTOP), kMargin);
            auto*            list = new wxBoxSizer(wxVERTICAL);
            wxFlexGridSizer* keys = nullptr;
            for (const auto& setting : settings)
                if (setting.section == section)
                    addSetting(setting, list, keys);
            root->Add(list, 0, ui::framework::wx::combineFlags(wxEXPAND, wxLEFT, wxRIGHT), kMargin);
        }

        SetSizer(root); // deletes the previous one
        FitInside();
        ThemeManager::get().apply(this); // it is built again when settings are added
        markConflicts();
        Layout();
    }

    void SettingsPanel::addSetting(const Setting& setting, wxSizer* sizer, wxFlexGridSizer*& keys)
    {
        auto&             settings = SettingsRegistry::getInstance();
        const std::string value    = settings.get(setting.key);
        Row               row;
        row.key = setting.key;

        switch (setting.kind)
        {
            case Kind::Toggle:
                keys     = nullptr;
                row.show = addToggle(setting, value, sizer);
                break;
            case Kind::Choice:
                keys     = nullptr;
                row.show = addChoice(setting, value, sizer);
                break;
            case Kind::KeyBind:
                row.keys = addKeyBind(setting, value, sizer, keys);
                row.show = [recorder = row.keys](const std::string& v) { recorder->SetValue(v); };
                if (!setting.note.empty())
                    keys = nullptr; // the note goes below, the next key binds in a new grid
                break;
            default:
                return;
        }
        addNote(setting, sizer);

        subscriptions_.push_back(settings.subscribe(setting.key, [this, show = row.show](const std::string& v) {
            show(v);
            markConflicts();
        }));
        rows_.push_back(std::move(row));
    }

    std::function<void(const std::string&)> SettingsPanel::addToggle(const Setting& setting, const std::string& value, wxSizer* sizer)
    {
        // A checkbox label can't wrap: the label is a text beside it,
        // which toggles it too.
        auto* box  = new wxCheckBox(this, wxID_ANY, wxString());
        auto* text = new wxStaticText(this, wxID_ANY, tr(setting.label));
        box->SetName(tr(setting.label)); // what screen readers announce
        box->SetValue(value == "1");
        text->Wrap(FromDIP(kTextWidth) - box->GetBestSize().GetWidth() - FromDIP(4));
        box->Bind(wxEVT_CHECKBOX, [key = setting.key](const wxCommandEvent& event) {
            SettingsRegistry::getInstance().set(key, event.IsChecked() ? "1" : "0");
        });
        text->Bind(wxEVT_LEFT_UP, [key = setting.key, box](const wxMouseEvent& /*event*/) {
            SettingsRegistry::getInstance().set(key, box->GetValue() ? "0" : "1");
        });
        auto* line = new wxBoxSizer(wxHORIZONTAL);
        line->Add(box, 0, wxALIGN_TOP);
        line->Add(text, 1, wxLEFT | wxALIGN_TOP, FromDIP(4));
        sizer->Add(line, 0, wxEXPAND | wxTOP, 6);
        return [box](const std::string& v) { box->SetValue(v == "1"); };
    }

    std::function<void(const std::string&)> SettingsPanel::addChoice(const Setting& setting, const std::string& value, wxSizer* sizer)
    {
        auto* label = new wxStaticText(this, wxID_ANY, tr(setting.label));
        label->Wrap(FromDIP(kTextWidth));
        sizer->Add(label, 0, wxTOP, 6);
        auto* choice = new wxChoice(this, wxID_ANY);
        for (const auto& option : setting.choices)
            choice->Append(tr(option.label));
        choice->SetMinSize(wxSize(FromDIP(kLabelFloor), -1)); // a long option doesn't widen the panel
        auto selectionOf = [choices = setting.choices](const std::string& v) {
            const auto found = std::ranges::find_if(choices, [&](const auto& c) { return c.value == v; });
            return found != choices.end() ? static_cast<int>(found - choices.begin()) : wxNOT_FOUND;
        };
        choice->SetSelection(selectionOf(value));
        choice->Bind(wxEVT_CHOICE, [key = setting.key, choices = setting.choices](const wxCommandEvent& event) {
            const int selection = event.GetSelection();
            if (selection >= 0 && static_cast<std::size_t>(selection) < choices.size())
                SettingsRegistry::getInstance().set(key, choices[static_cast<std::size_t>(selection)].value);
        });
        sizer->Add(choice, 0, wxEXPAND | wxTOP, 2);
        return [choice, select = std::move(selectionOf)](const std::string& v) { choice->SetSelection(select(v)); };
    }

    ui::widgets::KeyBindButton* SettingsPanel::addKeyBind(const Setting& setting, const std::string& value, wxSizer* sizer,
                                                          wxFlexGridSizer*& keys)
    {
        // Consecutive key binds share a grid: the recorders and reset
        // buttons line up, and only the label gives way when narrow.
        if (keys == nullptr)
        {
            keys = new wxFlexGridSizer(3, FromDIP(4), FromDIP(6));
            keys->AddGrowableCol(0, 1);
            sizer->Add(keys, 0, wxEXPAND | wxTOP, 4);
        }
        auto* label = new wxStaticText(this, wxID_ANY, tr(setting.label), wxDefaultPosition, wxDefaultSize,
                                       wxST_ELLIPSIZE_END);
        label->SetToolTip(tr(setting.label));
        label->SetMinSize(wxSize(FromDIP(kLabelFloor), -1));
        auto* recorder = new ui::widgets::KeyBindButton(this, value, [key = setting.key](const std::string& v) {
            SettingsRegistry::getInstance().set(key, v);
        });
        auto* reset    = new wxButton(this, wxID_ANY, wxString::FromUTF8("\u21BA"), wxDefaultPosition, wxDefaultSize,
                                      wxBU_EXACTFIT); // ↺
        reset->SetToolTip(tr("settings.keys.reset_tooltip"));
        reset->Bind(wxEVT_BUTTON, [key = setting.key](const wxCommandEvent& /*event*/) { SettingsRegistry::getInstance().reset(key); });
        auto* cell = new wxBoxSizer(wxHORIZONTAL); // fills the column, centred in the row
        cell->Add(label, 1, wxALIGN_CENTER_VERTICAL);
        keys->Add(cell, 1, wxEXPAND);
        keys->Add(recorder, 0, wxEXPAND);
        keys->Add(reset, 0, wxALIGN_CENTER_VERTICAL);
        return recorder;
    }

    void SettingsPanel::addNote(const Setting& setting, wxSizer* sizer)
    {
        if (setting.note.empty())
            return;
        // A web address in the note (e.g. a privacy policy) is shown as a link that opens the browser.
        const NoteParts parts   = splitAtUrl(tr(setting.note));
        const auto      addText = [&](const wxString& text) {
            if (text.empty())
                return;
            auto* note = new wxStaticText(this, wxID_ANY, text);
            ThemeManager::setRole(note, Role::Muted);
            note->Wrap(FromDIP(kTextWidth));
            sizer->Add(note, 0, wxTOP, 2);
        };
        addText(parts.before);
        if (!parts.url.empty())
            sizer->Add(new wxHyperlinkCtrl(this, wxID_ANY, parts.url, parts.url), 0, wxTOP, 2);
        addText(parts.after);
    }

    void SettingsPanel::markConflicts()
    {
        std::map<std::string, int> uses;
        for (const auto& row : rows_)
            if (row.keys != nullptr && !row.keys->GetValue().empty())
                ++uses[row.keys->GetValue()];
        const auto& theme = framework::wx::theme::ThemeManager::get();
        for (const auto& row : rows_)
        {
            if (row.keys == nullptr)
                continue;
            const bool conflict = !row.keys->GetValue().empty() && uses[row.keys->GetValue()] > 1;
            row.keys->SetForegroundColour(conflict ? theme.palette().error : wxNullColour);
            if (!conflict)
                theme.apply(row.keys);
            row.keys->SetToolTip(conflict ? tr("settings.keys.conflict") : wxString());
            row.keys->Refresh();
        }
    }
} // namespace ui::panels
