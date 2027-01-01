#include "menu_model.hpp"

#include "ui/framework/wx/locale/locale.hpp"

#include <utility>
#include <wx/control.h>

namespace ui::menus
{
    namespace
    {
        using ui::framework::wx::locale::tr;

        void add(wxMenu& menu, const wxString& label, std::function<void()> action)
        {
            const int id = menu.Append(wxID_ANY, label)->GetId();
            menu.Bind(wxEVT_MENU, [action = std::move(action)](wxCommandEvent& /*event*/) { action(); }, id);
        }
    } // namespace

    MenuModel::MenuModel(const wxString& name, const std::vector<Hidden>& hidden, const Actions& actions)
        : wxMenu(wxControl::EscapeMnemonics(name))
    {
        add(*this, tr("models.hide"), actions.hide);
        add(*this, tr("models.show_only"), actions.showOnly);
        if (!hidden.empty())
        {
            auto* names = new wxMenu;
            for (const Hidden& model : hidden)
                add(*names, wxControl::EscapeMnemonics(model.name), [show = actions.show, id = model.id] { show(id); });
            AppendSubMenu(names, tr("models.show"));
            add(*this, tr("models.show_all"), actions.showAll);
        }
        AppendSeparator();
        add(*this, tr("models.focus"), actions.focus);
        add(*this, tr("toolbar.transform.move"), actions.move);
        add(*this, tr("toolbar.transform.rotate"), actions.rotate);
        add(*this, tr("toolbar.transform.scale"), actions.scale);
        add(*this, tr("toolbar.transform.paint"), actions.paint);
        AppendSeparator();
        add(*this, tr("edit.title"), actions.shape);
        add(*this, tr("section.title"), actions.split);
        AppendSeparator();
        add(*this, tr("models.duplicate"), actions.duplicate);
        add(*this, tr("models.delete"), actions.remove);
    }
} // namespace ui::menus
