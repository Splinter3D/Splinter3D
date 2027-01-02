#pragma once

#include "application/service/printer_catalog.hpp"

#include <array>
#include <functional>
#include <wx/panel.h>

class wxCheckBox;
class wxChoice;
class wxSpinCtrlDouble;
class wxToggleButton;

namespace ui::toolbars
{
    // The printer last picked, kept in the settings file (only edited here).
    // Named after the Split page, where it was picked at first.
    inline constexpr const char* kPrinterSetting         = "section.printer"; // a PrinterCatalog id; empty: custom size
    inline constexpr const char* kPrinterVolumeSetting   = "section.volume";  // "220 220 250", mm
    inline constexpr const char* kPrinterRoundBedSetting = "section.round_bed";

    /**
     * @brief The printer everything is made for: models are split to fit it,
     * laid on its plate, and sliced for its bed. One for the whole window.
     *
     * A list of the catalog's, and under it a button with its size, which
     * reveals fields to change that: the printer is then "Custom size". The
     * fields are a panel of their own (see GetSizePanel()), which goes where
     * there is room for it.
     */
    class PrinterPicker final : public wxPanel
    {
      public:
        using ChosenPrinter = application::service::ChosenPrinter;

        /** @brief The size panel is the parent's too; hidden at first. */
        PrinterPicker(wxWindow* parent, application::service::PrinterCatalog printers);

        [[nodiscard]] ChosenPrinter GetChosen() const;

        /** @brief Makes it narrower, or back as wide as it is usually, if its row has this much room too many, or too little if negative. */
        void TakeRoom(int room);

        /** @brief Invoked when the user picks another one, or changes its size. */
        void SetOnChanged(std::function<void(const ChosenPrinter&)> callback);

        [[nodiscard]] wxPanel* GetSizePanel() const noexcept
        {
            return size_;
        }

        /** @brief Shows or hides the fields, as a click on the size would. */
        void ShowSize(bool shown);

        /** @brief Invoked when the fields come or go. */
        void SetOnSizeShown(std::function<void(bool shown)> callback);

      private:
        void makeSizePanel();
        void restore();
        void save() const;
        // The one of the catalog picked, or nullptr for a custom size.
        [[nodiscard]] const application::service::Printer* known() const;
        void                                               onPicked();
        void                                               onSizeEdited();
        void                                               tell();
        // Writes the size on the button, and in the fields if the printer is the catalog's.
        void showSizeOf();

        application::service::PrinterCatalog      printers_;
        std::function<void(const ChosenPrinter&)> on_changed_;
        std::function<void(bool)>                 on_size_shown_;
        wxChoice*                                 printer_ = nullptr;
        wxToggleButton*                           button_  = nullptr;
        wxPanel*                                  size_    = nullptr;
        std::array<wxSpinCtrlDouble*, 3>          volume_{};
        wxCheckBox*                               round_ = nullptr;
    };

    /** @brief "250 x 210 x 220 mm", or its diameter and height if the bed is round. */
    [[nodiscard]] wxString describeVolume(const application::service::BuildVolume& volume);
} // namespace ui::toolbars
