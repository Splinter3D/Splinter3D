#pragma once

#include "application/service/layer_preview.hpp"
#include "application/service/print_settings.hpp"
#include "application/service/printer_catalog.hpp"
#include "application/tasks/print_tasks.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <wx/scrolwin.h>

class wxButton;
class wxCheckBox;
class wxChoice;
class wxPanel;
class wxSpinCtrlDouble;
class wxStaticText;

namespace ui::panels
{
    // What the page was last set to, kept in the settings file (only edited here).
    inline constexpr const char* kPrintSlicerSetting         = "print.slicer"; // one of kSlicerIds
    inline constexpr const char* kPrintLayerSetting          = "print.layer";  // mm
    inline constexpr const char* kPrintWallsSetting          = "print.walls";
    inline constexpr const char* kPrintInfillSetting         = "print.infill";         // %
    inline constexpr const char* kPrintPatternSetting        = "print.infill_pattern"; // one of kInfillPatternIds
    inline constexpr const char* kPrintSupportsSetting       = "print.supports";
    inline constexpr const char* kPrintBrimSetting           = "print.brim";
    inline constexpr const char* kPrintMachineSetting        = "print.set_up_printer";
    inline constexpr const char* kPrintMaterialSetting       = "print.material"; // the id of one of kPrintMaterials
    inline constexpr const char* kPrintNozzleSetting         = "print.nozzle";   // mm
    inline constexpr const char* kPrintTemperatureSetting    = "print.temperature";
    inline constexpr const char* kPrintBedTemperatureSetting = "print.bed_temperature";

    /**
     * @brief Saves models as 3MF files ready to slice, with their colours and
     * how to print them, or slices them to G-code (see docs/PRINTING.md). A side dock page.
     *
     * Plates are those of the window's printer (see toolbars::PrinterPicker).
     * Every choice is kept in the settings.
     *
     * What would be sliced here can be looked at first, layer by layer, in
     * the 3D view.
     */
    class PrintPanel final : public wxScrolledWindow
    {
      public:
        struct Actions
        {
            /** Asks where to, and saves the models the window has in mind. */
            std::function<void(const application::service::PrintSettings&)> save = nullptr;
            /** Slices those models, and shows their layers; ends with ShowSliced(), or with changed(). */
            std::function<void(const application::service::PrintSettings&)> preview = nullptr;
            /** What was sliced is no longer what would be. */
            std::function<void()> changed = nullptr;
        };

        PrintPanel(wxWindow* parent, application::service::ChosenPrinter printer, Actions actions);

        /** @brief The user picked another printer, or another size of it. */
        void UsePrinter(application::service::ChosenPrinter printer);

        /** @brief What the page is set to. */
        [[nodiscard]] application::service::PrintSettings GetSettings() const;

        /** @brief How many models would be saved: the button is disabled while there is none. */
        void SetTargetCount(std::size_t models);

        /** @brief The files are written: tells where. */
        void ShowResult(const application::tasks::PrintReport& report);

        /** @brief Models are sliced, to be looked at: tells what printing them takes. Null if they could not be, with the reason unless the user stopped it. */
        void ShowSliced(const application::service::SlicedPrint* print, const std::string& why = {});

        /** @brief What was sliced, or about to be, is gone: what ShowSliced() told about it goes too. */
        void ForgetSliced();

      private:
        void addQualityControls(wxSizer* page);
        void addMachineControls(wxSizer* page);
        void restore();
        void save() const;
        // A choice changed: keeps it, and forgets what was sliced with others.
        void               onChanged();
        void               showPrinter();
        void               enableButtons();
        void               say(const wxString& text);
        [[nodiscard]] bool isSlicedHere() const;
        // Only what the slicer picked takes can be set.
        void showChoices();
        void onMaterialPicked();

        Actions                             actions_;
        application::service::ChosenPrinter printer_;
        std::size_t                         models_        = 0;
        bool                                isAboutSliced_ = false; // what it says last

        wxStaticText*     printerText_    = nullptr;
        wxStaticText*     obstacle_       = nullptr;
        wxChoice*         slicer_         = nullptr;
        wxPanel*          quality_        = nullptr;
        wxSpinCtrlDouble* layer_          = nullptr;
        wxSpinCtrlDouble* walls_          = nullptr;
        wxSpinCtrlDouble* infill_         = nullptr;
        wxChoice*         pattern_        = nullptr;
        wxCheckBox*       supports_       = nullptr;
        wxCheckBox*       brim_           = nullptr;
        wxPanel*          machineBox_     = nullptr;
        wxCheckBox*       machine_        = nullptr;
        wxStaticText*     machineNote_    = nullptr;
        wxChoice*         material_       = nullptr;
        wxSpinCtrlDouble* nozzle_         = nullptr;
        wxSpinCtrlDouble* temperature_    = nullptr;
        wxSpinCtrlDouble* bedTemperature_ = nullptr;
        wxButton*         save_           = nullptr;
        wxButton*         preview_        = nullptr;
        wxStaticText*     result_         = nullptr;
    };
} // namespace ui::panels
