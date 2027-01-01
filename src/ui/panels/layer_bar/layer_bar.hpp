#pragma once

#include "application/service/layer_preview.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <wx/panel.h>

class wxButton;
class wxChoice;
class wxMenu;
class wxSizer;
class wxStaticText;

namespace ui::widgets
{
    class Timeline;
}

namespace ui::panels
{
    /**
     * @brief Under the 3D view while it shows what would be printed: which
     * layer of which plate that is, a line to go to any other, a button to
     * see only some of the models, what the colours are, and a button to save it as it is. Only there meanwhile.
     */
    class LayerBar final : public wxPanel
    {
      public:
        using ShownLayer = application::service::ShownLayer;

        struct Actions
        {
            /** Nothing if nothing is. */
            std::function<std::optional<ShownLayer>()>                shown = nullptr;
            std::function<void(std::size_t plate, std::size_t layer)> show  = nullptr;
            /** Only these models of the plate; all without any. */
            std::function<void(const application::service::ChosenModels&)> only  = nullptr;
            std::function<void()>                                          save  = nullptr;
            std::function<void()>                                          close = nullptr;
            /** Shows a menu, and tells whether it did: if not, it comes under the button. */
            std::function<bool(wxMenu&)> popUp = nullptr;
        };

        LayerBar(wxWindow* parent, Actions actions);

        /** @brief To be called whenever it comes, goes, or is at another layer. */
        void Follow();

      private:
        void begin(const ShownLayer& shown); // another print, or another plate of it
        void chooseModels();
        void nameModels(const ShownLayer& shown); // on the button
        void listKinds(const application::service::SlicedPlate& plate);
        bool fitKinds(); // gives them as many lines as it takes; whether that is another height
        void goTo(double layer);

        Actions                                                  actions_;
        std::shared_ptr<const application::service::SlicedPrint> print_; // the one it was made for last
        std::size_t                                              plate_    = 0;
        wxChoice*                                                plates_   = nullptr;
        wxButton*                                                models_   = nullptr;
        wxStaticText*                                            text_     = nullptr;
        wxButton*                                                save_     = nullptr;
        wxButton*                                                close_    = nullptr;
        widgets::Timeline*                                       timeline_ = nullptr;
        wxSizer*                                                 kinds_    = nullptr;
    };
} // namespace ui::panels
