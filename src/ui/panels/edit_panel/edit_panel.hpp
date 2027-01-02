#pragma once

#include "application/service/shaping.hpp"
#include "application/tasks/edit_tasks.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>
#include <wx/scrolwin.h>
#include <wx/string.h>

class wxButton;
class wxCheckBox;
class wxChoice;
class wxFlexGridSizer;
class wxSpinCtrlDouble;
class wxStaticText;
class wxToggleButton;

namespace ui::panels
{
    // What the page was last set to, kept in the settings file (only edited here).
    inline constexpr const char* kEditJointSetting         = "edit.joint"; // a HandJointKind, as a number
    inline constexpr const char* kEditJointSizeSetting     = "edit.joint_size";
    inline constexpr const char* kEditJointLengthSetting   = "edit.joint_length";
    inline constexpr const char* kEditClearanceSetting     = "edit.clearance";
    inline constexpr const char* kEditDrillDiameterSetting = "edit.drill_diameter";
    inline constexpr const char* kEditDrillDepthSetting    = "edit.drill_depth";

    /**
     * @brief Shapes models, and puts parts together by hand (see
     * docs/EDITING.md). A side dock page.
     *
     * Most of it is done with a tool, one at a time: while it is on, clicks
     * on the models in the 3D view say where. A tool stays on for the next
     * click, until it is turned off, another one is picked, or the page goes.
     * Every change is a task and an undo step; what came of the last one is
     * told under its tool.
     */
    class EditPanel final : public wxScrolledWindow
    {
      public:
        using ModelId      = application::service::ModelId;
        using SurfacePoint = application::service::SurfacePoint;
        using Vec3         = application::service::Vec3;

        /** @brief A selected model. */
        struct Part
        {
            ModelId  id = 0;
            wxString name;
        };

        /** @brief Makes a task for the scene of the 3D view. */
        using MakeTask = std::function<application::tasks::Task(application::service::SceneService&, application::tasks::SceneEditor&)>;
        /** @brief Told where a model was clicked. */
        using Picked = std::function<void(ModelId, const SurfacePoint&)>;

        struct Actions
        {
            /** The selected models. */
            std::function<std::vector<Part>()> selected = nullptr;
            /** The box around these models; around all if none is given. */
            std::function<std::optional<application::service::Box3>(const std::vector<ModelId>&)> bounds = nullptr;
            std::function<void(const MakeTask&)>                                                  edit   = nullptr;
            /** Mirrors the selected models across an axis. */
            std::function<void(std::size_t axis)>            mirror = nullptr;
            std::function<void(const std::vector<ModelId>&)> select = nullptr;
            /** Has clicks on models told there, instead of selecting them; or no longer, given nothing. */
            std::function<void(Picked)>                   pick       = nullptr;
            std::function<void(const std::vector<Vec3>&)> showPoints = nullptr;
            /** Leaves a model undrawn, for what it hides to be clicked; or none. */
            std::function<void(std::optional<ModelId>)> setAside = nullptr;
        };

        EditPanel(wxWindow* parent, Actions actions);

        /** @brief The selection changed, or the models did. */
        void RefreshSelection();

        /** @brief Clicks go back to selecting models. False if they were. */
        bool EndTool();

      private:
        // What clicks do.
        enum class Tool : std::uint8_t
        {
            Fit,
            Joint,
            Drill,
            Ground,
            Measure,
        };

        static constexpr std::size_t kTools = 5;

        // What a page tells under what it is about: tools, then the rest.
        enum class About : std::uint8_t
        {
            Fit,
            Joint,
            Drill,
            Ground,
            Measure,
            Combine,
        };

        void        addFitControls(wxSizer* page);
        void        addJointControls(wxSizer* page);
        void        addSolidControls(wxSizer* page);
        void        addDrillControls(wxSizer* page);
        void        addCombineControls(wxSizer* page);
        void        addMeasureControls(wxSizer* page);
        void        addTool(wxWindow* box, wxSizer* layout, Tool tool, const char* label);
        static void addKept(wxSpinCtrlDouble* field, const char* key);

        void useTool(Tool tool, bool on);
        void startTool();
        void onPicked(ModelId id, const SurfacePoint& where);
        void fit(const application::tasks::OnModel& where);
        void join(const application::tasks::OnModel& where);
        void drill(const application::tasks::OnModel& where);
        void ground(const application::tasks::OnModel& where);
        void measure(const application::tasks::OnModel& where);
        void turn();
        void addSolid();
        void combine(application::service::Combination how);

        // Starts a task, and tells how it went there: done() once it worked.
        using Make = std::function<application::tasks::Task(application::service::SceneService&, application::tasks::SceneEditor&, application::tasks::Edited)>;
        void edit(About about, const Make& make, std::function<void(const application::tasks::EditReport&)> done);

        void                                          say(About about, const wxString& text);
        void                                          showSolid();
        void                                          onJointKind();
        [[nodiscard]] application::service::HandJoint joint() const;
        // The part clicked when placing joints, and the other one; nullptr without two parts.
        [[nodiscard]] const Part* mainPart() const;
        [[nodiscard]] const Part* otherPart() const;

        // A side of a part against another's, as the last one was put.
        struct Fitted
        {
            ModelId      model = 0;
            SurfacePoint against;
        };

        Actions                                    actions_;
        std::vector<Part>                          parts_; // selected
        std::optional<Tool>                        tool_;
        std::optional<application::tasks::OnModel> first_; // clicked, for tools that take two
        std::optional<Fitted>                      fitted_;
        std::size_t                                joints_ = 0; // made since the tool is on
        std::array<wxToggleButton*, kTools>        toggles_{};
        std::array<wxStaticText*, kTools + 1>      texts_{};
        wxButton*                                  turn_        = nullptr;
        wxChoice*                                  jointKind_   = nullptr;
        wxChoice*                                  jointOn_     = nullptr;
        wxSpinCtrlDouble*                          jointSize_   = nullptr;
        wxSpinCtrlDouble*                          jointLength_ = nullptr;
        wxSpinCtrlDouble*                          clearance_   = nullptr;
        wxChoice*                                  solid_       = nullptr;
        std::array<wxStaticText*, 3>               sizeNames_{};
        std::array<wxSpinCtrlDouble*, 3>           sizes_{};
        wxSpinCtrlDouble*                          drillDiameter_ = nullptr;
        wxSpinCtrlDouble*                          drillDepth_    = nullptr;
        wxCheckBox*                                drillThrough_  = nullptr;
        std::array<wxButton*, 3>                   mirrors_{};
        wxChoice*                                  combineOn_   = nullptr;
        wxCheckBox*                                combineKeep_ = nullptr;
        wxButton*                                  subtract_    = nullptr;
        wxButton*                                  intersect_   = nullptr;
    };
} // namespace ui::panels
