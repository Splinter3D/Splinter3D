#pragma once

#include "application/service/model_loads.hpp"

#include <optional>
#include <wx/arrstr.h>
#include <wx/dialog.h>

class wxChoice;
class wxSpinCtrlDouble;

namespace ui::panels
{
    inline constexpr double kWeakestForce   = 0.1; // N
    inline constexpr double kStrongestForce = 100'000.0;

    /** @brief The directions a force can take, as kForceDirections lists them. */
    [[nodiscard]] wxArrayString forceDirectionNames();

    /** @brief What the user makes of a force. */
    struct ForceEdit
    {
        std::optional<application::service::ForceDirection> way;             // nothing: the one it has
        double                                              newtons = 0.0;   // how strong it is
        bool                                                isMoved = false; // it is to be put elsewhere as well, with a click on its model
    };

    /** @brief Asks what a force that is on a model should become: ShowModal() gives wxID_OK if it is to change. */
    class ForceDialog final : public wxDialog
    {
      public:
        ForceDialog(wxWindow* parent, const application::service::ModelLoads::Row& force);

        [[nodiscard]] ForceEdit GetEdit() const;

      private:
        void addFields(wxSizer* layout, const application::service::ModelLoads::Row& force);
        void addButtons(wxSizer* layout);

        wxChoice*         direction_ = nullptr;
        wxSpinCtrlDouble* newtons_   = nullptr;
        bool              is_moved_  = false;
    };
} // namespace ui::panels
