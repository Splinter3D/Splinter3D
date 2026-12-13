#pragma once

#include <cstddef>
#include <functional>
#include <wx/combobox.h>
#include <wx/spinctrl.h>
#include <wx/tglbtn.h>
#include <wx/wx.h>

namespace ui::toolbars
{
    /**
     * @brief Bar exposing the position (mm) and rotation (degrees) of the
     * currently loaded model, under tool buttons ("Move", "Rotate" and
     * "Plane cut"). Clicking a button reveals its fields directly below
     * the buttons, inline in the toolbar's own layout; clicking it again
     * (or the other button) hides them.
     *
     * The fields are a plain, embedded panel rather than a floating popup
     * on purpose: a popup would grab the mouse while open, which prevents
     * clicking anywhere else - including the 3D viewport - while the user
     * still needs to interact with it (e.g. to drag a gizmo or pick a
     * model). Embedding the fields means showing them only changes the
     * toolbar's own height; it never blocks input to the rest of the
     * window.
     *
     * Undo and Redo buttons, shaped like them, sit at the right end: they
     * send ids::history commands to the frame, which also enables them
     * (wxEVT_UPDATE_UI).
     *
     * Tool buttons start disabled: callers should enable them (SetEnabled)
     * once a model is loaded, and disable them again once it isn't. This
     * bar has no idea whether a model is loaded - that decision belongs to
     * whoever owns both the model viewer and this toolbar.
     */
    class TransformToolbar : public wxPanel
    {
      public:
        /**
         * @brief Constructs the transform bar. Both buttons start disabled.
         *
         * @param parent Parent window that owns the bar.
         */
        explicit TransformToolbar(wxWindow* parent);

        /**
         * @brief Enables or disables both buttons.
         *
         * Disabling also hides the fields panel and resets both buttons to
         * their unpressed state.
         */
        void SetEnabled(bool enabled);

        /**
         * @brief Resets all six fields back to 0.
         */
        void ResetValues();

        /**
         * @brief Sets the list of loaded model names shown in the target
         * dropdown of both panels. "All models" is always prepended and
         * kept selected if it already was, or if the previously selected
         * name is no longer present in `modelNames`.
         */
        void SetTargets(const wxArrayString& modelNames);

        /**
         * @brief Shows an extra "{count} selected" entry, after the model
         * names, while count >= 2 models are selected; removes it otherwise
         * (falling back to "All models" if it was chosen).
         */
        void SetSelectionCount(std::size_t count);

        /**
         * @brief Currently selected target (shared by both panels): -1
         * means "All models", -2 the selection entry (see
         * SetSelectionCount()), otherwise a 0-based index into the names
         * passed to the last SetTargets() call.
         */
        [[nodiscard]] int GetTargetIndex() const;

        /**
         * @brief Puts both dropdowns on a target (as GetTargetIndex()
         * numbers them) without invoking the target-changed callback. An
         * index with no entry selects "All models".
         */
        void SetTargetIndex(int index);

        /**
         * @brief Unpresses both buttons and hides the fields, as clicking
         * the pressed one would.
         */
        void CloseActiveTool();

        /**
         * @brief Invoked whenever the user picks a different target in
         * either panel's dropdown, with the same value GetTargetIndex()
         * would then return.
         */
        void SetOnTargetChanged(std::function<void(int)> callback);

        /**
         * @brief Which tool's fields are currently shown, if any. The two
         * panels are mutually exclusive: showing one hides the other.
         */
        enum class ActiveTool
        {
            None,
            Move,
            Rotate,
            Cut
        };

        struct PlaneCutValues
        {
            double x        = 0.0;
            double y        = 0.0;
            double z        = 0.0;
            double rotateX  = 0.0;
            double rotateY  = 0.0;
            double rotateZ  = 0.0;
            int    keepMode = 0;
        };

        [[nodiscard]] ActiveTool GetActiveTool() const;

        /**
         * @brief Presses tool's button and shows its fields, as clicking it
         * would (None: CloseActiveTool()). Does nothing while disabled.
         */
        void OpenTool(ActiveTool tool);

        /**
         * @brief Invoked whenever the active tool changes (a panel is
         * shown, hidden, or the bar gets disabled), with the same value
         * GetActiveTool() would then return.
         */
        void SetOnActiveToolChanged(std::function<void(ActiveTool)> callback);

        /** @brief Invoked when Apply is pressed in the plane-cut panel. */
        void SetOnCutRequested(std::function<void(const PlaneCutValues&)> callback);
        /** @brief Invoked when the plane's position or rotation is edited. */
        void SetOnCutPlaneChanged(std::function<void(const PlaneCutValues&)> callback);
        /** @brief Sets position fields from a viewport right-drag. */
        void SetCutPlanePosition(double x, double y, double z);

        [[nodiscard]] wxSpinCtrlDouble* GetCutX() const
        {
            return cut_x_;
        }

        [[nodiscard]] wxSpinCtrlDouble* GetCutY() const
        {
            return cut_y_;
        }

        [[nodiscard]] wxSpinCtrlDouble* GetCutZ() const
        {
            return cut_z_;
        }

        [[nodiscard]] wxSpinCtrlDouble* GetCutRotateX() const
        {
            return cut_rotate_x_;
        }

        [[nodiscard]] wxSpinCtrlDouble* GetCutRotateY() const
        {
            return cut_rotate_y_;
        }

        [[nodiscard]] wxSpinCtrlDouble* GetCutRotateZ() const
        {
            return cut_rotate_z_;
        }

        [[nodiscard]] wxComboBox* GetCutKeepMode() const
        {
            return cut_keep_mode_;
        }

        [[nodiscard]] wxButton* GetCutApplyButton() const
        {
            return cut_apply_;
        }

        // Position spin controls, in millimeters.
        [[nodiscard]] wxSpinCtrlDouble* GetMoveX() const
        {
            return move_x_;
        }

        [[nodiscard]] wxSpinCtrlDouble* GetMoveY() const
        {
            return move_y_;
        }

        [[nodiscard]] wxSpinCtrlDouble* GetMoveZ() const
        {
            return move_z_;
        }

        // Rotation spin controls, in degrees.
        [[nodiscard]] wxSpinCtrlDouble* GetRotateX() const
        {
            return rotate_x_;
        }

        [[nodiscard]] wxSpinCtrlDouble* GetRotateY() const
        {
            return rotate_y_;
        }

        [[nodiscard]] wxSpinCtrlDouble* GetRotateZ() const
        {
            return rotate_z_;
        }

        [[nodiscard]] wxToggleButton* GetUndoButton() const
        {
            return undo_button_;
        }

        [[nodiscard]] wxToggleButton* GetRedoButton() const
        {
            return redo_button_;
        }

      private:
        [[nodiscard]] PlaneCutValues GetCutPlaneValues() const;

        // Creates the square icon-on-top toggle button used to show/hide a
        // group's fields panel ("Move" / "Rotate").
        wxToggleButton* MakeToggle(const wxBitmap& icon, const wxString& label);

        // A button shaped like the toggles, sending command `id` (Undo / Redo).
        wxToggleButton* MakeHistoryButton(int id, const char* iconSvg, const wxString& label, const wxString& tooltip);

        // Builds the embedded panel with the "target" dropdown and the
        // "X/Y/Z fields + unit" for one tool. outTarget receives the
        // created target combo, outX/outY/outZ the created spin controls.
        // The panel is added to `fields_sizer_`, initially hidden.
        wxPanel* MakeFieldsPanel(const wxString&    unit,
                                 double             min_range,
                                 double             max_range,
                                 double             increment,
                                 int                digits,
                                 wxComboBox*&       outTarget,
                                 wxSpinCtrlDouble*& outX,
                                 wxSpinCtrlDouble*& outY,
                                 wxSpinCtrlDouble*& outZ);

        // Keeps both panels' target dropdowns in sync with `source`, then
        // notifies on_target_changed_.
        void OnTargetComboChanged(wxComboBox* source);

        // Shows `panel` (hiding the other one) and re-layouts the toolbar
        // and its parent so the new height takes effect immediately.
        void ShowFieldsPanel(wxPanel* panel);

        // Hides both panels and re-layouts, without touching button state.
        void HideFieldsPanels();

        // Notifies on_active_tool_changed_ with GetActiveTool().
        void NotifyActiveToolChanged();

        // Rebuilds both dropdowns: "All models", the model names, and the
        // selection entry if any, then selects `target` (GetTargetIndex()'s numbering).
        void FillTargets(int target);

        wxArrayString                   model_names_;
        std::size_t                     selection_count_     = 0;
        wxComboBox*                     move_target_combo_   = nullptr;
        wxComboBox*                     rotate_target_combo_ = nullptr;
        std::function<void(int)>        on_target_changed_;
        std::function<void(ActiveTool)> on_active_tool_changed_;

        wxToggleButton* move_button_   = nullptr;
        wxToggleButton* rotate_button_ = nullptr;
        wxToggleButton* undo_button_   = nullptr;
        wxToggleButton* redo_button_   = nullptr;

        wxPanel* move_panel_   = nullptr;
        wxPanel* rotate_panel_ = nullptr;

        wxSpinCtrlDouble*                          move_x_        = nullptr;
        wxSpinCtrlDouble*                          move_y_        = nullptr;
        wxSpinCtrlDouble*                          move_z_        = nullptr;
        wxSpinCtrlDouble*                          rotate_x_      = nullptr;
        wxSpinCtrlDouble*                          rotate_y_      = nullptr;
        wxSpinCtrlDouble*                          rotate_z_      = nullptr;
        wxPanel*                                   cut_panel_     = nullptr;
        wxToggleButton*                            cut_button_    = nullptr;
        wxSpinCtrlDouble*                          cut_x_         = nullptr;
        wxSpinCtrlDouble*                          cut_y_         = nullptr;
        wxSpinCtrlDouble*                          cut_z_         = nullptr;
        wxSpinCtrlDouble*                          cut_rotate_x_  = nullptr;
        wxSpinCtrlDouble*                          cut_rotate_y_  = nullptr;
        wxSpinCtrlDouble*                          cut_rotate_z_  = nullptr;
        wxComboBox*                                cut_keep_mode_ = nullptr;
        wxButton*                                  cut_apply_     = nullptr;
        std::function<void(const PlaneCutValues&)> on_cut_requested_;
        std::function<void(const PlaneCutValues&)> on_cut_plane_changed_;
    };

} // namespace ui::toolbars
