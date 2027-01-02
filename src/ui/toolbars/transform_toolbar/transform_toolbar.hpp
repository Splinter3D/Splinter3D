#pragma once

#include "paint_panel.hpp"
#include "scale_panel.hpp"
#include "ui/toolbars/printer_picker/printer_picker.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>
#include <wx/combobox.h>
#include <wx/spinctrl.h>
#include <wx/tglbtn.h>
#include <wx/wx.h>

namespace ui::toolbars
{
    /**
     * @brief Bar at the top of the window: the brand, then a square toggle
     * button per tool that changes the models: "Move" (mm), "Rotate"
     * (degrees), "Scale" (see ScalePanel) and "Paint" (see PaintPanel).
     * Clicking a button reveals its fields directly below the buttons, inline
     * in the toolbar's own layout; clicking it again (or another one) hides
     * them.
     *
     * The fields are a plain, embedded panel rather than a floating popup
     * on purpose: a popup would grab the mouse while open, which prevents
     * clicking anywhere else - including the 3D viewport - while the user
     * still needs to interact with it (e.g. to drag a gizmo or pick a
     * model). Embedding the fields means showing them only changes the
     * toolbar's own height; it never blocks input to the rest of the
     * window.
     *
     * At the right end, the printer everything is made for (see
     * PrinterPicker), whose size is changed below the buttons as well. Then,
     * shaped like the tools: whether the models are shown in the workshop, which the window sees to, then Undo and Redo, which send
     * ids::history commands to the frame, which also enables them
     * (wxEVT_UPDATE_UI).
     *
     * The tools start disabled: callers should enable them (SetEnabled)
     * once a model is loaded, and disable them again once it isn't. This
     * bar has no idea whether a model is loaded - that decision belongs to
     * whoever owns both the model viewer and this toolbar.
     */
    class TransformToolbar : public wxPanel
    {
      public:
        /**
         * @brief Constructs the transform bar. The tools start disabled.
         *
         * @param parent Parent window that owns the bar.
         */
        explicit TransformToolbar(wxWindow* parent);

        /**
         * @brief Enables or disables the tools.
         *
         * Disabling also hides the fields panel and resets every button to
         * its unpressed state.
         */
        void SetEnabled(bool enabled);

        /**
         * @brief Resets the fields of Move and Rotate back to 0.
         */
        void ResetValues();

        /**
         * @brief Sets the list of loaded model names shown in the target
         * dropdown of each panel. "All models" is always prepended and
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
         * @brief Currently selected target (shared by the panels): -1
         * means "All models", -2 the selection entry (see
         * SetSelectionCount()), otherwise a 0-based index into the names
         * passed to the last SetTargets() call.
         */
        [[nodiscard]] int GetTargetIndex() const;

        /**
         * @brief Puts the dropdowns on a target (as GetTargetIndex()
         * numbers them) without invoking the target-changed callback. An
         * index with no entry selects "All models".
         */
        void SetTargetIndex(int index);

        /**
         * @brief Unpresses the tools' buttons and hides the fields, as
         * clicking the pressed one would.
         */
        void CloseActiveTool();

        /**
         * @brief Invoked whenever the user picks a different target in
         * a panel's dropdown, with the same value GetTargetIndex()
         * would then return.
         */
        void SetOnTargetChanged(std::function<void(int)> callback);

        /**
         * @brief Which tool's fields are currently shown, if any. The
         * panels are mutually exclusive: showing one hides the others.
         */
        enum class ActiveTool : std::uint8_t
        {
            None,
            Move,
            Rotate,
            Scale,
            Paint,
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

        [[nodiscard]] ScalePanel* GetScale() const
        {
            return scale_;
        }

        [[nodiscard]] PaintPanel* GetPaint() const
        {
            return paint_;
        }

        [[nodiscard]] PrinterPicker* GetPrinterPicker() const
        {
            return printer_;
        }

        /** @brief The button of a tool; null for None. */
        [[nodiscard]] wxToggleButton* GetButton(ActiveTool tool) const;

        /** @brief Pressed while the models are shown in the workshop. */
        [[nodiscard]] wxToggleButton* GetSceneButton() const
        {
            return scene_button_;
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
        // A tool: its button, and what it reveals.
        struct Tool
        {
            ActiveTool      id      = ActiveTool::None;
            wxToggleButton* button  = nullptr;
            wxPanel*        panel   = nullptr;
            wxComboBox*     targets = nullptr; // null if it acts on what is clicked
        };

        // Creates the square icon-on-top toggle button used to show/hide a
        // tool's fields panel.
        wxToggleButton* MakeToggle(const char* iconSvg, const wxString& label, const wxString& tooltip);

        // A button shaped like the toggles, sending command `id` (Undo / Redo).
        wxToggleButton* MakeHistoryButton(int id, const char* iconSvg, const wxString& label, const wxString& tooltip);

        // What one tool's fields accept.
        struct FieldsRange
        {
            wxString unit;
            double   min       = 0.0;
            double   max       = 0.0;
            double   increment = 1.0;
            int      digits    = 0;
        };

        // The controls of one tool's fields panel.
        struct FieldsControls
        {
            wxComboBox*       target = nullptr;
            wxSpinCtrlDouble* x      = nullptr;
            wxSpinCtrlDouble* y      = nullptr;
            wxSpinCtrlDouble* z      = nullptr;
        };

        // Builds the embedded panel with the "target" dropdown and the
        // "X/Y/Z fields + unit" for one tool; out receives its controls.
        wxPanel* MakeFieldsPanel(const FieldsRange& range, FieldsControls& out);

        // Adds the tool's button to `buttons` and its panel below them.
        void AddTool(const Tool& tool, wxSizer* buttons);

        // Keeps the panels' target dropdowns in sync with `source`, then
        // notifies on_target_changed_.
        void OnTargetComboChanged(const wxComboBox* source);

        // Presses the button of `tool` alone and shows its panel alone (none
        // for None), and re-layouts the toolbar and its parent so the new
        // height takes effect immediately.
        void ShowTool(ActiveTool tool);

        // Makes room for what is shown below the buttons.
        void FitFields();

        // Notifies on_active_tool_changed_ with GetActiveTool().
        void NotifyActiveToolChanged();

        // Rebuilds the dropdowns: "All models", the model names, and the
        // selection entry if any, then selects `target` (GetTargetIndex()'s numbering).
        void FillTargets(int target, bool areNew);

        [[nodiscard]] const wxComboBox* targets() const; // any of them: they say the same

        wxArrayString                   model_names_;
        std::size_t                     selection_count_ = 0;
        std::vector<Tool>               tools_;
        std::function<void(int)>        on_target_changed_;
        std::function<void(ActiveTool)> on_active_tool_changed_;

        wxToggleButton* scene_button_ = nullptr;
        wxToggleButton* undo_button_  = nullptr;
        wxToggleButton* redo_button_  = nullptr;

        ScalePanel*    scale_   = nullptr;
        PaintPanel*    paint_   = nullptr;
        PrinterPicker* printer_ = nullptr;

        wxSpinCtrlDouble* move_x_   = nullptr;
        wxSpinCtrlDouble* move_y_   = nullptr;
        wxSpinCtrlDouble* move_z_   = nullptr;
        wxSpinCtrlDouble* rotate_x_ = nullptr;
        wxSpinCtrlDouble* rotate_y_ = nullptr;
        wxSpinCtrlDouble* rotate_z_ = nullptr;
    };

} // namespace ui::toolbars
