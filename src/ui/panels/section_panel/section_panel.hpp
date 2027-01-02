#pragma once

#include "application/service/cut_placement.hpp"
#include "application/service/model_loads.hpp"
#include "application/service/printer_catalog.hpp"
#include "application/tasks/section_tasks.hpp"
#include "application/tasks/split_history.hpp"
#include "application/tasks/strain_tasks.hpp"
#include "ui/panels/section_panel/force_dialog.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <wx/scrolwin.h>
#include <wx/timer.h>

class wxButton;
class wxCheckBox;
class wxChoice;
class wxListBox;
class wxSpinCtrlDouble;
class wxStaticText;
class wxToggleButton;

namespace ui::widgets
{
    class StageBar;
}

namespace ui::panels
{
    // What the page was last set to, kept in the settings file (only edited here).
    inline constexpr const char* kSectionJointSetting     = "section.joint"; // a joint type's id, or "none"
    inline constexpr const char* kSectionClearanceSetting = "section.clearance";
    inline constexpr const char* kSectionOrientSetting    = "section.orient";
    inline constexpr const char* kSectionAssembledSetting = "section.assembled";
    inline constexpr const char* kSectionDirectionSetting = "section.force_direction"; // a ForceDirection, as a number
    inline constexpr const char* kSectionNewtonsSetting   = "section.force_newtons";
    inline constexpr const char* kSectionWeightSetting    = "section.weight";

    /**
     * @brief Splits models into parts that fit a printer (see
     * docs/SECTIONING.md). A side dock page.
     *
     * The user picks how the parts are held together and laid out; the printer
     * is the window's (see toolbars::PrinterPicker). Another one also sets the
     * clearance usual for its kind. Every choice is kept in the settings.
     *
     * Forces, and points that hold the model, can be put on it with clicks in
     * the 3D view; joints are then made for them, and the page can have the
     * model drawn in the colours of its strain. A double click on one in the
     * list edits it, or has it put elsewhere with one more click on its model.
     *
     * Models can also be cut along a plane the user places, with the same
     * joints: the page sets it across an axis, at a position and tilted, and
     * has it drawn in the 3D view, where it can be dragged. It is hidden once
     * it has cut.
     *
     * While models are split, a bar below the buttons shows how far they are
     * and what is being done. Then the page tells what the last split gave: parts,
     * joints, plates, support, what to buy, and what to know before printing.
     * An assembly guide of it can be saved as a PDF, and its parts shown going
     * back together. All are about its parts, so they go when the split is
     * undone, and come back when it is redone.
     */
    class SectionPanel final : public wxScrolledWindow
    {
      public:
        using AssemblyPlans = application::tasks::AssemblyPlans;
        using LoadRow       = application::service::ModelLoads::Row;

        struct Actions
        {
            /** Splits the models the window has in mind; how many it started. */
            std::function<std::size_t(const application::tasks::SectionOptions&)> split = nullptr;
            /** How far the models being split are; nothing if none is. */
            std::function<std::optional<application::service::SplitStatus>()> splitStatus = nullptr;
            /** Writes these models to a folder, one file each. */
            std::function<void()> exportParts = nullptr;
            /** The models there are, and those undo or redo can bring back: what is known of the others is forgotten. */
            std::function<std::vector<application::service::ModelId>()> knownModels = nullptr;
            /** Writes how to put the split models back together. */
            std::function<void(const AssemblyPlans&)> saveGuide = nullptr;
            /** Shows the split models going back together; false if none can. */
            std::function<bool(const application::tasks::SplitHistory&)> playAssembly = nullptr;
            /** Shows the split models put together, or no longer does; false if none can be. */
            std::function<bool(bool shown, const application::tasks::SplitHistory&)> viewAssembled = nullptr;
            /** Cuts those of these models a plane goes through (the options'); how many it started. */
            std::function<std::size_t(const application::tasks::SectionOptions&)> cut = nullptr;
            /** The box around the models the window has in mind, if any. */
            std::function<std::optional<application::service::Box3>()> targetBounds = nullptr;
            /** Draws where a cut would be made, around that box; or no longer does (null). */
            std::function<void(const application::service::CutPlacement*, const application::service::Box3&)> showPlane = nullptr;
            /** Says what clicks on the models put there. */
            std::function<void(application::service::LoadTool, application::service::ForceDirection, double newtons)> placeLoads = nullptr;
            /** The forces and the points that hold, of every model. */
            std::function<std::vector<LoadRow>()>       loads      = nullptr;
            std::function<void(const LoadRow&, double)> setNewtons = nullptr;
            std::function<void(const LoadRow&)>         removeLoad = nullptr;
            /** Changes a force; without a direction, it keeps its own. */
            std::function<void(const LoadRow&, std::optional<application::service::ForceDirection>, double newtons)> editLoad = nullptr;
            /** The next click on its model puts that one there; or no longer does (null). Not told when it did: loads changed then. */
            std::function<void(const LoadRow*)> moveLoad = nullptr;
            /** Draws how strained models are, or no longer does; with their own weight or not. */
            std::function<void(bool shown, bool weight)> showStrain = nullptr;
        };

        SectionPanel(wxWindow* parent, application::service::ChosenPrinter printer, Actions actions);
        ~SectionPanel() override;
        SectionPanel(const SectionPanel&)            = delete;
        SectionPanel& operator=(const SectionPanel&) = delete;
        SectionPanel(SectionPanel&&)                 = delete;
        SectionPanel& operator=(SectionPanel&&)      = delete;

        /** @brief The user picked another printer, or another size of it. */
        void UsePrinter(application::service::ChosenPrinter printer);

        /** @brief What the page is set to. */
        [[nodiscard]] application::tasks::SectionOptions GetOptions() const;

        /**
         * @brief How many models the buttons would act on: they are disabled
         * while there is none. Not the assembly's: they are about what was
         * split, whatever is selected (see ShowModels()). To be called when
         * they move as well: the cutting plane is placed by the box around them.
         */
        void SetTargetCount(std::size_t models);

        /** @brief The user drags the cutting plane: moves it to go through that point. */
        void MovePlane(const application::service::Vec3& through);

        /** @brief A split is over: what it gave, or nothing if it failed or was cancelled. */
        void ShowResult(const std::optional<application::tasks::SectionReport>& report);

        /** @brief The forces changed, or the models: lists them again. */
        void RefreshLoads();

        /** @brief The force, or the hold, that was to be put elsewhere stays where it is. False if none was. */
        bool EndMove();

        /** @brief Test-only: replaces the ForceDialog; nothing if the user cancels. */
        void SetAskForce(std::function<std::optional<ForceEdit>(const LoadRow&)> ask);

        /** @brief Whether split models are shown put together now: anything else that is done with them ends it. */
        void ShowAssembled(bool isShown);

        /** @brief How strained a model is, now that it is drawn so; and its joints, for one that was split. */
        void ShowStrain(const application::tasks::StrainReport& report);

        /**
         * @brief The models there are. What the last split gave is told, and
         * an assembly guide offered for every model whose parts are among
         * them: not once the split is undone. Forgets how strained other
         * models were.
         */
        void ShowModels(const std::vector<application::service::ModelId>& models);

      private:
        void addJointControls(wxSizer* page);
        void addLoadControls(wxSizer* page);
        void addLoadList(wxWindow* box, wxSizer* layout);
        void addCutControls(wxSizer* page);
        void addButtons(wxSizer* layout);
        void restore();
        void save() const;

        void showPrinter();
        void split();
        void cut();
        // A split or a cut starts: what the last one gave is over, unless it is still running.
        void startOver();
        void showText();
        void showNoneFits(); // what was split can't be put together any more
        void enableGuide();
        // While models are split: how far they are.
        void followSplit();

        // How splitting one model ended.
        struct Outcome
        {
            wxString                                   text;
            std::vector<application::service::ModelId> models; // its parts; none if it failed
        };

        // Whether it is about models that are there: a split can be undone.
        [[nodiscard]] bool isCurrent(const Outcome& outcome) const;

        // Where the cutting plane is, if it is shown.
        void onPlaneShown();
        void hidePlane();
        void onAxisPicked();
        void onPlaneEdited();
        // Draws the plane where it is now, around the models there are; its fields tell where that is.
        void refreshPlane();

        // The one being placed, or none.
        [[nodiscard]] application::service::LoadTool loadTool() const;
        void                                         pickLoadTool(application::service::LoadTool tool);
        void                                         placeLoads();
        // The row picked in the list, or nullptr.
        [[nodiscard]] const LoadRow* pickedLoad() const;
        void                         onLoadPicked();
        void                         onLoadDoubleClicked();
        void                         startMove(const LoadRow& row);
        void                         onNewtonsEdited();
        void                         showStrain();
        void                         onPageShown(wxShowEvent& event);
        void                         showStrainText();

        application::service::ChosenPrinter                     printer_;
        Actions                                                 actions_;
        std::vector<std::string>                                joints_; // ids, as joint_ lists them; empty for none
        wxStaticText*                                           printerText_ = nullptr;
        wxChoice*                                               joint_       = nullptr;
        wxSpinCtrlDouble*                                       clearance_   = nullptr;
        wxCheckBox*                                             orient_      = nullptr;
        wxCheckBox*                                             assembled_   = nullptr;
        wxChoice*                                               direction_   = nullptr;
        wxSpinCtrlDouble*                                       newtons_     = nullptr;
        wxToggleButton*                                         force_       = nullptr;
        wxToggleButton*                                         hold_        = nullptr;
        wxListBox*                                              loads_       = nullptr;
        wxStaticText*                                           moveText_    = nullptr; // while one is to be put elsewhere
        wxButton*                                               remove_      = nullptr;
        wxCheckBox*                                             weight_      = nullptr;
        wxCheckBox*                                             strain_      = nullptr;
        wxStaticText*                                           strainText_  = nullptr;
        wxCheckBox*                                             plane_       = nullptr;
        wxChoice*                                               across_      = nullptr;
        wxSpinCtrlDouble*                                       position_    = nullptr;
        std::array<wxStaticText*, 2>                            tiltNames_{};
        std::array<wxSpinCtrlDouble*, 2>                        tilts_{};
        wxButton*                                               cut_     = nullptr;
        wxStaticText*                                           cutText_ = nullptr;
        wxButton*                                               split_   = nullptr;
        wxButton*                                               export_  = nullptr;
        wxButton*                                               guide_   = nullptr;
        wxButton*                                               play_    = nullptr;
        wxToggleButton*                                         whole_   = nullptr; // the parts are shown put together
        ui::widgets::StageBar*                                  bar_     = nullptr; // while models are split
        wxStaticText*                                           doing_   = nullptr;
        wxTimer                                                 following_;
        std::chrono::steady_clock::time_point                   followed_; // last
        wxStaticText*                                           result_ = nullptr;
        std::vector<LoadRow>                                    rows_;        // as loads_ lists them
        std::function<std::optional<ForceEdit>(const LoadRow&)> ask_force_;   // test-only
        std::map<application::service::ModelId, wxString>       strains_;     // what is said of each model drawn so
        std::vector<Outcome>                                    outcomes_;    // of the last split, one per model
        application::tasks::SplitHistory                        history_;     // of every split, for the assembly guide
        std::vector<application::service::ModelId>              models_;      // those there are
        std::optional<application::service::Box3>               targets_;     // the box around those to be cut
        std::optional<application::service::CutPlacement>       placement_;   // of the cutting plane, once it was shown
        std::ptrdiff_t                                          running_ = 0; // models being split
    };
} // namespace ui::panels
