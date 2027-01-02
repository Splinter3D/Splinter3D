#pragma once

#include "application/service/length_unit.hpp"

#include <array>
#include <functional>
#include <optional>
#include <wx/panel.h>

class wxCheckBox;
class wxChoice;
class wxComboBox;
class wxSpinCtrlDouble;

namespace ui::toolbars
{
    // What the panel was last set to, kept in the settings file (only edited here).
    inline constexpr const char* kScaleUnitSetting = "scale.unit";             // a LengthUnitInfo::symbol
    inline constexpr const char* kScaleKeepSetting = "scale.keep_proportions"; // "1" or "0"

    /**
     * @brief The fields of the Scale tool: how large the target is along each
     * axis, in the unit picked, and how many percent of the size it came in.
     *
     * Typing a size asks for the target to be made that large; the other two
     * follow unless "Keep proportions" is off.
     */
    class ScalePanel final : public wxPanel
    {
      public:
        explicit ScalePanel(wxWindow* parent);

        struct Size
        {
            std::array<double, 3> millimeters{}; ///< along X, Y and Z
            double                percent = 100.0;
        };

        /** @brief Shows how large the target is; nothing disables the fields. */
        void Show(const std::optional<Size>& size);
        using wxPanel::Show;

        /** @brief Told by how much to scale the target along each axis, as the user wants another size. */
        void SetOnScaled(std::function<void(const std::array<double, 3>& factors)> callback);

        [[nodiscard]] wxComboBox* GetTargets() const noexcept
        {
            return targets_;
        }

        [[nodiscard]] wxSpinCtrlDouble* GetSize(std::size_t axis) const
        {
            return sizes_.at(axis);
        }

        [[nodiscard]] wxSpinCtrlDouble* GetPercent() const noexcept
        {
            return percent_;
        }

        [[nodiscard]] wxChoice* GetUnits() const noexcept
        {
            return units_;
        }

        [[nodiscard]] wxCheckBox* GetKeep() const noexcept
        {
            return keep_;
        }

      private:
        void onSizeEdited(std::size_t axis);
        void onPercentEdited();
        void onUnitPicked();
        void scale(const std::array<double, 3>& factors);
        void showSize();

        [[nodiscard]] const application::service::LengthUnitInfo& unit() const;

        wxComboBox*                                       targets_ = nullptr;
        std::array<wxSpinCtrlDouble*, 3>                  sizes_{};
        wxChoice*                                         units_   = nullptr;
        wxSpinCtrlDouble*                                 percent_ = nullptr;
        wxCheckBox*                                       keep_    = nullptr;
        std::optional<Size>                               size_;
        std::function<void(const std::array<double, 3>&)> on_scaled_;
    };
} // namespace ui::toolbars
