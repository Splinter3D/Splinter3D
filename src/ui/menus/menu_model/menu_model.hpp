#pragma once

#include "application/service/scene_service.hpp"

#include <functional>
#include <vector>
#include <wx/menu.h>

namespace ui::menus
{
    /**
     * @brief What can be done with a model that was clicked in the 3D view.
     *
     * Hidden models can't be clicked: as long as there are some, it also lists
     * them, to show them again. It is made for one click, so it is not in the
     * MenuRegistry.
     */
    class MenuModel : public wxMenu
    {
      public:
        struct Hidden
        {
            application::service::ModelId id = 0;
            wxString                      name;
        };

        struct Actions
        {
            std::function<void()>                              hide;
            std::function<void()>                              showOnly;
            std::function<void(application::service::ModelId)> show; // one of the hidden ones
            std::function<void()>                              showAll;
            std::function<void()>                              focus;
            std::function<void()>                              move;
            std::function<void()>                              rotate;
            std::function<void()>                              scale;
            std::function<void()>                              paint;
            std::function<void()>                              shape;
            std::function<void()>                              split;
            std::function<void()>                              duplicate;
            std::function<void()>                              remove;
        };

        /** @param name That of the model clicked. */
        MenuModel(const wxString& name, const std::vector<Hidden>& hidden, const Actions& actions);
    };
} // namespace ui::menus
