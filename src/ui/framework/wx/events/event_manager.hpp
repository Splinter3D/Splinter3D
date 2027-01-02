#pragma once

#include "event_binder.hpp"

#include <functional>
#include <memory>
#include <vector>
#include <wx/spinctrl.h>

namespace ui::framework::wx::events
{
    /**
     * @brief Central manager responsible for registering application events.
     *
     * The EventManager owns all event binders and executes their registration.
     *
     * Each binder handles one specific category of events:
     *
     * - MenuEvents       : File/Edit/Help menus
     * - HistoryEvents    : Undo/redo (menu, buttons, shortcuts)
     * - ThemeEvents      : Theme switching
     * - LocaleEvents     : Language switching
     * - ShortcutEvents   : Keyboard shortcuts
     * - WindowEvents     : Window lifecycle actions
     *
     * ---
     *
     * Example:
     *
     * @code{.cpp}
     * wx::events::EventManager events(frame);
     * events.bindAll();
     * @endcode
     */
    class EventManager
    {
      public:
        struct Callbacks
        {
            std::function<void()> onNew;
            std::function<void()> onOpen;
            std::function<void()> onSave;
            std::function<void()> onExit;
            std::function<void()> onUndo;
            std::function<void()> onRedo;
            // Whether there is something to undo / redo now (enables the menu items and buttons).
            std::function<bool()> canUndo;
            std::function<bool()> canRedo;
            // Each opens its side dock page, or closes it when it is the open one.
            std::function<void()> onModelsPanel;
            std::function<void()> onSectionPanel;
            std::function<void()> onPrintPanel;
            std::function<void()> onEditPanel;
            std::function<void()> onTasksPanel;
            std::function<void()> onSettingsPanel;
            // False when nothing was selected (the key goes on to the focused control).
            std::function<bool()> onDeleteSelection;
            // Hides the selected models; false when nothing was selected (the key goes on).
            std::function<bool()> onHideSelection;
            // Duplicates the selected models; false when nothing was selected (the key goes on).
            std::function<bool()> onDuplicateSelection;
            // Makes one model of the selected ones; false when less than two were (the key goes on).
            std::function<bool()> onUniteSelection;
            // Selects every model; false when there is none, or a text field
            // has the focus (the key goes on: it selects the text).
            std::function<bool()> onSelectAll;
            // Closes the transform tool and clears the selection; false
            // when there was neither (the key goes on).
            std::function<bool()>          onDeselect;
            std::function<void()>          onTransformChanged;
            std::vector<wxSpinCtrlDouble*> transformControls;
        };

        /**
         * @brief Creates an event manager for a frame.
         *
         * @param frame Window receiving the wxWidgets events.
         * @param callbacks What the events do in the rest of the window (see Callbacks).
         */
        explicit EventManager(wxFrame* frame, Callbacks callbacks = {});

        /**
         * @brief Registers all application events.
         */
        void bindAll();

      private:
        std::vector<std::unique_ptr<EventBinder>> binders_;
    };

} // namespace ui::framework::wx::events
