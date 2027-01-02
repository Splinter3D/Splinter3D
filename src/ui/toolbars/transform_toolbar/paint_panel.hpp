#pragma once

#include "application/service/paint.hpp"

#include <functional>
#include <vector>
#include <wx/panel.h>

class wxButton;
class wxChoice;
class wxSizer;
class wxSpinCtrlDouble;
class wxToggleButton;

namespace ui::toolbars
{
    class Swatch;

    /**
     * @brief The controls of the Paint tool: a colour (or the eraser), and
     * what a click on a model colours with it: under a brush of some size,
     * everything up to an edge, or the whole model.
     */
    class PaintPanel final : public wxPanel
    {
      public:
        explicit PaintPanel(wxWindow* parent);

        [[nodiscard]] const application::service::PaintTool& GetTool() const noexcept
        {
            return tool_;
        }

        /** @brief Invoked with each change of GetTool(). */
        void SetOnChanged(std::function<void()> callback);
        /** @brief Invoked when the user wants the paint off every model picked. */
        void SetOnCleared(std::function<void()> callback);

        /** @brief Picks a colour, added to those shown if it is not one of them; none picks the eraser. */
        void PickColour(const std::optional<application::service::Rgb>& colour);
        void PickReach(application::service::PaintReach reach);

        /** @brief Every colour shown, in order. */
        [[nodiscard]] std::vector<application::service::Rgb> GetColours() const;

        [[nodiscard]] wxSpinCtrlDouble* GetDiameter() const noexcept
        {
            return diameter_;
        }

        [[nodiscard]] wxButton* GetClear() const noexcept
        {
            return clear_;
        }

      private:
        void addSwatch(const application::service::Rgb& colour);
        void askColour();
        void showTool();
        void changed();

        application::service::PaintTool tool_;
        wxSizer*                        row_ = nullptr;
        std::vector<Swatch*>            swatches_;
        wxToggleButton*                 eraser_   = nullptr;
        wxChoice*                       reach_    = nullptr;
        wxSpinCtrlDouble*               diameter_ = nullptr;
        wxButton*                       clear_    = nullptr;
        std::function<void()>           on_changed_;
        std::function<void()>           on_cleared_;
    };
} // namespace ui::toolbars
