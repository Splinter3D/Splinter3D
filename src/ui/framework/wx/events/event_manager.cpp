#include "event_manager.hpp"

#include "history_events/history_events.hpp"
#include "locale_events/locale_events.hpp"
#include "menu_events/menu_events.hpp"
#include "shortcut_events/shortcut_events.hpp"
#include "theme_events/theme_events.hpp"
#include "widget_events/widget_events.hpp"
#include "window_events/window_events.hpp"

#include <utility>

namespace ui::framework::wx::events
{
    namespace
    {
        // A shortcut that always does something (the key stops there).
        std::function<bool()> always(std::function<void()> action)
        {
            return [action = std::move(action)] {
                if (action)
                    action();
                return true;
            };
        }
    } // namespace

    EventManager::EventManager(wxFrame* frame, Callbacks callbacks)
    {
        if (frame == nullptr)
            return;

        binders_.emplace_back(
            std::make_unique<MenuEvents>(
                frame,
                std::move(callbacks.onNew),
                std::move(callbacks.onOpen),
                std::move(callbacks.onSave),
                std::move(callbacks.onExit)));

        binders_.emplace_back(
            std::make_unique<HistoryEvents>(
                frame,
                std::move(callbacks.onUndo),
                std::move(callbacks.onRedo),
                std::move(callbacks.canUndo),
                std::move(callbacks.canRedo)));

        binders_.emplace_back(
            std::make_unique<ThemeEvents>(frame));

        binders_.emplace_back(
            std::make_unique<LocaleEvents>(frame));

        binders_.emplace_back(
            std::make_unique<ShortcutEvents>(
                frame,
                std::map<std::string, std::function<bool()>>{
                    {"keys.model_management", always(std::move(callbacks.onModelsPanel))},
                    {"keys.section_panel", always(std::move(callbacks.onSectionPanel))},
                    {"keys.print_panel", always(std::move(callbacks.onPrintPanel))},
                    {"keys.edit_panel", always(std::move(callbacks.onEditPanel))},
                    {"keys.tasks_panel", always(std::move(callbacks.onTasksPanel))},
                    {"keys.settings_panel", always(std::move(callbacks.onSettingsPanel))},
                    {"keys.delete_model", std::move(callbacks.onDeleteSelection)},
                    {"keys.hide_selection", std::move(callbacks.onHideSelection)},
                    {"keys.duplicate", std::move(callbacks.onDuplicateSelection)},
                    {"keys.unite", std::move(callbacks.onUniteSelection)},
                    {"keys.select_all", std::move(callbacks.onSelectAll)},
                    {"keys.deselect", std::move(callbacks.onDeselect)},
                }));

        binders_.emplace_back(
            std::make_unique<WidgetEvents>(
                frame,
                std::move(callbacks.transformControls),
                std::move(callbacks.onTransformChanged)));

        binders_.emplace_back(
            std::make_unique<WindowEvents>(frame));
    }

    void EventManager::bindAll()
    {
        for (auto& binder : binders_)
        {
            if (binder)
                binder->bind();
        }
    }

} // namespace ui::framework::wx::events
