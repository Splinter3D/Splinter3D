#pragma once

#include "application/commands/history.hpp"
#include "application/service/assembly_show.hpp"
#include "application/service/cut_placement.hpp"
#include "application/service/layer_preview.hpp"
#include "application/service/model_loads.hpp"
#include "application/service/paint.hpp"
#include "application/service/print_settings.hpp"
#include "application/service/scene_geometry.hpp"
#include "application/service/scene_service.hpp"
#include "application/service/selection.hpp"
#include "application/service/split_progress.hpp"
#include "application/tasks/print_tasks.hpp"
#include "application/tasks/section_tasks.hpp"
#include "application/tasks/split_history.hpp"
#include "application/tasks/strain_tasks.hpp"
#include "application/tasks/task_manager.hpp"
#include "application/tasks/union_tasks.hpp"
#include "platform/settings/settings_registry.hpp"
#include "ui/framework/occt/frame_pace.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <wx/glcanvas.h>
#include <wx/image.h>
#include <wx/panel.h>
#include <wx/string.h>
#include <wx/timer.h>

class gp_Pnt;

namespace ui::framework::occt
{
    class WorkshopScene;

    // Settings the viewer declares (see platform::settings::SettingsRegistry).
    inline constexpr const char* kMeshPrecisionSetting = "import.mesh_precision"; // "single" or "double"
    inline constexpr const char* kComputeBRepSetting   = "import.compute_brep";   // convert each import to a B-Rep
    inline constexpr const char* kSmoothShadingSetting = "viewer.smooth_shading";
    inline constexpr const char* kWorkshopSetting      = "viewer.workshop"; // models are shown in a workshop
    inline constexpr const char* kAnimationsSetting    = "viewer.animations";
    inline constexpr const char* kClickMenuSetting     = "viewer.click_menu"; // a click on a model offers what can be done with it

    class ModelViewerPanel final : public wxPanel
    {
      public:
        // Move (millimeters) and rotate (degrees, around the origin) values
        // currently applied to a given target. See setTransform().
        using TransformValues = application::service::Transform;

        // Target index meaning "the selected models, as one group" (with at
        // least two selected). Its transform is an offset, all zero when the
        // selection changes: the group turns by its angles (X, then Y, then
        // Z) around the centre of the models' combined bounding box, taken
        // when the selection changed, then moves by its move. See
        // application::service::placeInGroup().
        static constexpr int kSelectionTarget = -2;

        explicit ModelViewerPanel(wxWindow* parent);
        ~ModelViewerPanel() override;
        ModelViewerPanel(const ModelViewerPanel&)            = delete;
        ModelViewerPanel& operator=(const ModelViewerPanel&) = delete;
        ModelViewerPanel(ModelViewerPanel&&)                 = delete;
        ModelViewerPanel& operator=(ModelViewerPanel&&)      = delete;

        void newFile();
        // Asks for an STL file with a dialog, then loadFile()s it.
        void openFile();
        // Asks for a destination with a dialog, then exportFile()s to it.
        void saveFile();

        // Starts importing an STL file in the background (a task); the model
        // appears once it is read. Returns false only if the viewer could not
        // start; import errors show on the task's card. Its mesh precision and
        // whether a B-Rep conversion follows come from the settings.
        bool loadFile(const std::filesystem::path& path);

        // Starts writing the scene to an STL file in the background (a task).
        // Returns false (and logs) if no model is loaded or being imported;
        // errors show on the task's card.
        bool exportFile(const std::filesystem::path& path);

        // The background tasks working on this panel's scene (see TasksPanel).
        [[nodiscard]] application::tasks::TaskManager& tasks() noexcept;

        // True as soon as a shape is loaded in the viewer.
        [[nodiscard]] bool hasModel() const;

        // Where the camera looks from and at, which way is up, and how much
        // it sees: mm from the top to the bottom of the view.
        struct CameraState
        {
            std::array<double, 3> eye{};
            std::array<double, 3> center{};
            std::array<double, 3> up{};
            double                scale = 1.0;
        };

        // The open models (ids, names, shapes, placements, B-Reps), whether
        // each is shown, the selection and the camera, to carry over to
        // another viewer.
        struct ModelsSnapshot // NOLINT(bugprone-exception-escape): only Microsoft's std::map may throw when it is moved
        {
            std::vector<application::service::SceneService::Model> models;
            std::vector<bool>                                      visibility;
            std::vector<application::service::ModelId>             selected; // in the order picked
            std::optional<CameraState>                             camera;   // none before the viewport exists
            application::service::ModelLoads                       loads;
            application::tasks::SplitHistory                       splits;
        };

        // Copies the open models (shapes are shared, not duplicated).
        // Meant for when no task is pending: a model still being imported
        // is not in it.
        [[nodiscard]] ModelsSnapshot SnapshotModels() const;

        // Adds a snapshot's models with their ids, names, placements,
        // B-Reps and visibility, selects what it had selected, and puts the
        // camera where it was (else frames every model). Waits for the
        // viewport to exist if it doesn't yet: until its first paint, or the
        // next event loop pass, whichever comes first.
        void AdoptModels(ModelsSnapshot snapshot);

        // Display names of every currently loaded model, in load order.
        // Index i matches setTransform()/GetTransform()'s targetIndex.
        [[nodiscard]] std::vector<wxString> GetModelNames() const;

        // Stable ids of every loaded model, same order as GetModelNames().
        [[nodiscard]] std::vector<application::service::ModelId> GetModelIds() const;
        // Those, and the ones Undo() or Redo() can bring back.
        [[nodiscard]] std::vector<application::service::ModelId> GetKnownModelIds() const;

        [[nodiscard]] std::vector<bool> GetModelVisibility() const;
        void                            SetModelVisibility(int modelIndex, bool visible);
        void                            RemoveModel(int modelIndex);
        // Removes these models (one undo step).
        void RemoveModels(const std::vector<int>& modelIndices);
        // Adds copies of these models where they are (same shape, placement,
        // B-Rep and visibility; named after them, see SceneService::baseName),
        // copies times over. Returns the copies' indices, in the order added.
        std::vector<int> DuplicateModels(const std::vector<int>& modelIndices, int copies);
        void             FocusModel(int modelIndex);

        // Told how splitting a model ended: what it gave, once its parts are
        // in the scene, or nothing if it failed or was cancelled (then its
        // task's card says why, and the model is untouched).
        using SplitCallback = std::function<void(const std::optional<application::tasks::SectionReport>&)>;

        // Starts replacing each of these models with parts that fit a printer
        // (see application::tasks::sectionTask()): a task and an undo step per
        // model. Leaves out those already being split. Returns how many it
        // started; done is told the end of each.
        std::size_t SplitModels(const std::vector<int>& modelIndices, const application::tasks::SectionOptions& options, const SplitCallback& done = {});

        // How far the models being split are, all together; nothing if none is.
        [[nodiscard]] std::optional<application::service::SplitStatus> GetSplitStatus() const;

        // Shows what moves on its own as it is that many seconds later: what
        // is over a model being split, and its parts, which then glide to
        // their plates. False once nothing moves. A timer sees to it.
        bool AdvanceAnimations(double seconds);

        // Has split models go back together, as an animation that can be
        // stopped, and looked at forwards and backwards (see
        // application::service::AssemblyMotion). Their parts are only drawn
        // elsewhere: they stay where they are, and can't be picked meanwhile.
        // Lasts until EndAssembly(), or any edit. Returns false if nothing of
        // what was split is there with something to put together; parts that
        // were scaled since don't count.
        bool PlayAssembly(const application::tasks::SplitHistory& history);
        // With few animations (see kAnimationsSetting), it waits for the user
        // to go from one step to the next, and nothing moves in between.
        // Shows split models put together, with nothing to play, until
        // EndAssembly() or any edit. Parts can be clicked on there: forces and
        // holds are put on them as they are seen. With ShowStrain(), each
        // joint is drawn through them in the colour of its own strain. False
        // as PlayAssembly() is.
        bool               ShowAssembled(const application::tasks::SplitHistory& history);
        [[nodiscard]] bool IsAssembledShown() const;
        // Of how many models the joints are drawn now.
        [[nodiscard]] std::size_t ShownJoints() const;
        // The one under way; null if none is.
        [[nodiscard]] const application::service::AssemblyShow* GetAssembly() const;
        void                                                    ChangeAssembly(const std::function<void(application::service::AssemblyShow&)>& change);
        void                                                    EndAssembly();
        // Invoked when one starts, moves, and ends.
        void SetOnAssemblyChanged(std::function<void()> callback);

        // Slices models in the background, then shows what would be printed in
        // their place, layer by layer (see layer_view.hpp). Until EndLayers(), or
        // until they change in any way, which also gives up slicing: done is
        // then not told. Models can't be picked meanwhile.
        void PreviewLayers(const std::vector<int>& modelIndices, const application::service::PrintSettings& settings, application::tasks::SliceCallback done);
        // What is shown; nothing if no print is.
        [[nodiscard]] std::optional<application::service::ShownLayer> GetLayers() const;
        void                                                          ShowLayer(std::size_t plate, std::size_t layer);
        // Only these models of the plate, until another plate is shown.
        void ShowLayersOf(application::service::ChosenModels models);
        void EndLayers();
        // The same, unless it is about these models.
        void KeepLayersOf(const std::vector<int>& modelIndices);
        // Invoked when they come, go, or won't come, and when another one is shown.
        void SetOnLayersChanged(std::function<void()> callback);

        // Told how uniting models ended: what it gave, or nothing if it failed
        // or was cancelled (then the models are untouched).
        using UnionCallback = std::function<void(const std::optional<application::tasks::UnionReport>&)>;

        // Starts replacing these models with one that holds them all (see
        // application::tasks::unionTask()): a task and an undo step. The
        // forces on them go to it. Returns false if there are less than two,
        // or if some are already being split or united.
        bool UniteModels(const std::vector<int>& modelIndices, const UnionCallback& done = {});

        // How large models are, all together.
        struct SizeValues
        {
            std::array<double, 3> millimeters{};   // along X, Y and Z
            double                percent = 100.0; // of the size they came in, on average
        };

        // That of a target (same indexing as setTransform()); nothing if it has no model.
        [[nodiscard]] std::optional<SizeValues> GetSize(int targetIndex) const;
        // Makes a target's models that many times as large along X, Y and Z,
        // all together, from the middle of what they stand on (see
        // application::tasks::scaleTask()): a task and an undo step. The
        // forces on them stay where they are on them.
        void ScaleModels(int targetIndex, const std::array<double, 3>& factors);

        // Turns a target's models into what a mirror across an axis (0: X,
        // 1: Y, 2: Z) would show, around their middle: an undo step.
        void MirrorModels(int targetIndex, std::size_t axis);

        // Starts a task that changes models, or adds some: an undo step. It is
        // made for the scene and the editor it is given. The view is framed
        // if all it does is add some.
        using MakeTask = std::function<application::tasks::Task(application::service::SceneService&, application::tasks::SceneEditor&)>;
        void Edit(const MakeTask& make);

        // From now on, a click on a model is told where it is instead of
        // selecting the model. Until called with nothing.
        using PickCallback = std::function<void(application::service::ModelId, const application::service::SurfacePoint&)>;
        void SetPickTool(PickCallback picked);
        // Draws points of the scene, and a line from each to the next, seen through the models; no more the ones before.
        void ShowPoints(const std::vector<application::service::Vec3>& points);
        // Leaves a model undrawn, and out of reach of clicks, as if it were
        // not there; the scene still shows it. Until called with another, or nothing.
        void SetAside(std::optional<application::service::ModelId> model);

        // The box around these models, in the scene; nothing if there is none.
        [[nodiscard]] std::optional<application::service::Box3> GetBounds(const std::vector<int>& modelIndices) const;
        // Those of these models a plane goes through, as far as the box around each tells.
        [[nodiscard]] std::vector<int> ModelsAcross(const application::service::Plane& plane, std::vector<int> modelIndices) const;

        // Draws where a cut would be made, for models in that box: a
        // see-through plane, and an arrow across it the user can drag it by.
        void ShowCutPlane(const application::service::CutPlacement& placement, const application::service::Box3& box);
        void HideCutPlane();
        // Told a point the plane should go through, as the user drags it: it only moves once shown there.
        void SetOnCutPlaneDragged(std::function<void(const application::service::Vec3& through)> callback);

        // Forces on the models, and the points that hold them (see
        // application::service::ModelLoads): drawn as red arrows and blue
        // balls, and what SplitModels() makes the joints for. Not undo steps.
        using LoadRow = application::service::ModelLoads::Row;

        // From now on, the left button paints models with this instead of
        // selecting and turning them (still beside them): a drag under the
        // brush, or a click up to the edges or the whole model. Each is a
        // task and an undo step. Until called with nothing.
        void SetPaintTool(const std::optional<application::service::PaintTool>& tool);
        // Takes the paint off a target's models (same indexing as setTransform()): an undo step.
        void ClearPaint(int targetIndex);

        // From now on, a click on a model puts one there instead of selecting it.
        void SetLoadTool(application::service::LoadTool tool, application::service::ForceDirection direction, double newtons);
        // Those of every model.
        [[nodiscard]] std::vector<LoadRow> GetLoads() const;
        void                               SetLoadNewtons(const LoadRow& row, double newtons);
        void                               RemoveLoad(const LoadRow& row);
        // Without a direction, a force keeps its own.
        void EditLoad(const LoadRow& row, std::optional<application::service::ForceDirection> way, double newtons);
        // The next click on its model puts it there. Until SetPickTool() is called, with nothing or for something else.
        void MoveLoad(const LoadRow& row);
        // Invoked after every change of what GetLoads() returns, but for models coming, going or turning.
        void SetOnLoadsChanged(std::function<void()> callback);

        // Told how strained a model is, each time it was worked out.
        using StrainCallback = std::function<void(const application::tasks::StrainReport&)>;

        // Draws models in the colours of how strained their loads make them
        // (see application::tasks::strainTask()), worked out in the
        // background, again when something changes. The parts of a split model
        // bear their forces together, as they do once assembled, and so do its
        // joints (see application::tasks::assemblyStrainTask()), unless one is
        // gone or was scaled. Their own weight counts if asked.
        // Until HideStrain().
        void ShowStrain(bool weight, StrainCallback done = {});
        void HideStrain();
        // To be called when how models are printed changes: it is worked out again, if it is shown.
        void RefreshStrain();

        // Asks for a file with a dialog, then writes how to put these split models back together to it.
        void saveGuide(const std::vector<std::shared_ptr<const application::service::AssemblyPlan>>& plans);

        // Asks for a 3MF file with a dialog, then exportPrint()s to it.
        void savePrint(const std::vector<int>& modelIndices, const application::service::PrintSettings& settings, std::function<void(const application::tasks::PrintReport&)> done = {});

        // Starts writing models as 3MF files, a file for each plate they take
        // (a task, see application/tasks/print_tasks.hpp). Asks before
        // replacing files the user was not asked about: others than `file`.
        // Returns false if that was declined, or (and logs) if there is no model.
        bool exportPrint(const std::vector<int>& modelIndices, const application::service::PrintSettings& settings, const std::filesystem::path& file,
                         std::function<void(const application::tasks::PrintReport&)> done = {});

        // Asks for a file with a dialog, then writeLayers()s what is shown to it.
        void saveLayers(std::function<void(const application::tasks::PrintReport&)> done = {});
        // Starts writing what was sliced as G-code, as exportPrint().
        bool writeLayers(const std::shared_ptr<const application::service::SlicedPrint>& print, const std::filesystem::path& file,
                         std::function<void(const application::tasks::PrintReport&)> done = {});

        // How exportFile() prepares a 3MF file.
        void SetPrintSettings(std::function<application::service::PrintSettings()> settings);

        // Asks for a folder with a dialog, then exportParts()s to it.
        void saveParts(const std::vector<int>& modelIndices);

        // Starts writing each of these models to its own STL file in folder
        // (a task), named after it. Asks before replacing files. Returns
        // false if that was declined, or (and logs) if there is no model.
        bool exportParts(const std::vector<int>& modelIndices, const std::filesystem::path& folder);

        // The models the user picked, drawn in a lighter shade: a click on a
        // model selects just it, Cmd/Ctrl-click adds or removes it, a click
        // on empty space clears the selection. Indices as GetModelNames(), in
        // the order they were picked. Hidden models can't be picked in the
        // viewport but can be selected (e.g. from the models list); hiding or
        // removing a model takes it out of the selection.
        [[nodiscard]] std::vector<int> GetSelectedIndices() const;
        void                           SelectOnly(int modelIndex);
        // The selection becomes these models (hidden or unknown ones left out).
        void Select(const std::vector<int>& modelIndices);
        void ToggleSelected(int modelIndex);
        void ClearSelection();
        // Invoked after every change of the selection.
        void SetOnSelectionChanged(std::function<void()> callback);
        // Invoked when a plain click selected a model: not one that was for a tool.
        void SetOnModelClicked(std::function<void(application::service::ModelId)> callback);
        // Invoked when a plain click on empty space cleared the selection.
        void SetOnBackgroundClicked(std::function<void()> callback);
        // The visible model under a canvas point (the nearest), or -1.
        [[nodiscard]] int PickModelAt(const wxPoint& point) const;

        // Moves (millimeters) and rotates (degrees, around the origin) a
        // model, replacing whatever transform was previously applied to it.
        // targetIndex selects which one: -1 applies the same absolute
        // transform to every loaded model, otherwise it is an index into
        // GetModelNames(). Does nothing if no model is loaded or the index
        // is out of range. Applies at once, unless a task is still changing
        // that model: then it is queued behind it (FIFO).
        void setTransform(int targetIndex, const TransformValues& transform);

        // Returns the move/rotate values currently applied to a target
        // (same indexing as setTransform). All-zero if targetIndex is -1
        // or out of range.
        [[nodiscard]] TransformValues GetTransform(int targetIndex) const;

        // Undo/redo of the edits to the scene: imports, moves (a gizmo drag,
        // or a burst of changes to the same target's fields, is one step),
        // scalings, removals, duplications, splits, unions and clearing it. Hiding a model, its mesh
        // precision and its B-Rep are not edits. Not while a task still
        // changes a model (an import still running doesn't count) or a
        // gizmo is being dragged. Undo()/Redo() return false when they can't.
        [[nodiscard]] bool CanUndo() const;
        [[nodiscard]] bool CanRedo() const;
        bool               Undo();
        bool               Redo();

        // What changing an import setting asks about the models already loaded.
        enum class LoadedModelsQuestion : std::uint8_t
        {
            Precision, // store their meshes in the new precision too?
            BRep,      // compute their B-Reps too?
        };

        // Which interactive 3D gizmo (if any) should be shown in the
        // viewport, mirroring the toolbar's active tool.
        enum class GizmoTool : std::uint8_t
        {
            None,
            Move,
            Rotate
        };

        // Shows/hides/repositions the interactive gizmo. `targetIndex` uses
        // the same indexing as setTransform(), but -1 ("all models") always
        // hides the gizmo since there is no single meaningful pivot for it;
        // kSelectionTarget shows it at the group's centre.
        void SetGizmoState(int targetIndex, GizmoTool tool);

        // Invoked whenever a gizmo drag changes a model's transform, so
        // callers (e.g. the numeric fields) can refresh from GetTransform().
        void SetOnGizmoChanged(std::function<void()> callback);

        // The printer whose plate models are shown on, in the workshop.
        void UsePrinter(const application::service::BuildVolume& printer);

        // Invoked with hasModel() every time a model is loaded or cleared,
        // so other widgets (e.g. the transform toolbar) can react.
        void SetOnModelStateChanged(std::function<void(bool)> callback);

#if defined(SPLINTER3D_TESTING)
        // Test-only: what a gizmo drag to `transform` on model `modelIndex`,
        // then the mouse button's release, do (a real drag needs the mouse
        // on a gizmo handle, which tests can't aim at).
        void SimulateGizmoDrag(int modelIndex, const TransformValues& transform);
        void SimulateGizmoRelease();

        // Test-only: the paint of a model; null if it has none.
        [[nodiscard]] std::shared_ptr<const application::service::Paint> GetPaint(int model) const
        {
            return scene_.models().at(static_cast<std::size_t>(model)).paint;
        }

        // Test-only: what a drag through these points with the brush does; false if there is no model under the first.
        bool SimulateStroke(const std::vector<wxPoint>& points);

        // Test-only: where the camera is.
        [[nodiscard]] std::array<double, 3> CameraEye() const;
        // Test-only: where a world point shows on the canvas.
        [[nodiscard]] wxPoint ProjectToCanvas(const gp_Pnt& point) const;

        // Test-only: the box around a model as it is drawn now, which is not where it is while it glides there.
        [[nodiscard]] std::optional<application::service::Box3> GetShownBounds(int modelIndex) const;

        // Test-only: the workshop around the models; null until the viewport exists.
        [[nodiscard]] const WorkshopScene* GetWorkshop() const;
        // Test-only: frames every displayed model.
        void FitAll();
        // Test-only: the view as it is now, drawn again in that many pixels.
        [[nodiscard]] wxImage Capture(const wxSize& size);
        // Test-only: what a left click (press and release in place) at
        // point does; toggle = Cmd/Ctrl held.
        void SimulateClick(const wxPoint& point, bool toggle);
        // Test-only: whether a cutting plane is drawn, and what dragging its
        // arrow does; false if it is not under `from`.
        [[nodiscard]] bool IsCutPlaneShown() const;
        bool               SimulateCutDrag(const wxPoint& from, const wxPoint& to);
        // Test-only: whether a model is drawn as selected.
        [[nodiscard]] bool IsHighlighted(int modelIndex) const;
        // Test-only: whether every model's click data (built in the
        // background after each load or mesh change) is in.
        [[nodiscard]] bool PickDataReady() const;
        // Test-only: whether every model's display data (prepared in the
        // background for large meshes) is in and handed to the viewer.
        [[nodiscard]] bool DisplayReady() const;
        // Test-only: whether a model is drawn in the colours of its strain.
        [[nodiscard]] bool IsStrainDrawn(int modelIndex) const;
        // Test-only: whether OCCT is hover-highlighting something.
        [[nodiscard]] bool HasHoverHighlight() const;
        // Test-only: whether smooth shading is applied to model presentations.
        [[nodiscard]] bool IsSmoothShadingEnabled() const;

        // Test-only: replaces the "convert loaded models too?" dialog shown
        // when an import setting changes (true = convert).
        void SetConfirmConvertLoaded(std::function<bool(LoadedModelsQuestion question, std::size_t models)> confirm);

        // Test-only: replaces the "replace these files?" dialog (true = replace).
        void SetConfirmOverwrite(std::function<bool(std::size_t files)> confirm);

        // Test-only: the models as the scene holds them.
        [[nodiscard]] const application::service::SceneService& Scene() const noexcept;
#endif

      private:
        class Viewer;
        struct Glider;

        void notifyModelStateChanged();

        // The scene as undo/redo keeps it, each model where it is headed (see latestTransform()).
        [[nodiscard]] application::commands::History::State captureState() const;
        void                                                endAssembly(bool glides);
        void                                                onShowChanged();
        // Split models going back together from where their parts are; nothing if none can.
        [[nodiscard]] std::optional<application::service::AssemblyShow> showOf(const application::tasks::SplitHistory& history) const;
        [[nodiscard]] std::vector<application::service::ModelId>        unscaledModels() const;
        // The split models every part of which is there, as it was cut.
        [[nodiscard]] std::vector<application::service::Assembly> wholeAssemblies() const;
        // What a split told of the strain of its model need not be worked out again, for the same loads.
        void rememberStrain(const application::tasks::SectionReport& report, bool weight, const geometry::section::Core& core);
        void cancelStrainOf(application::service::ModelId id);
        void updateStrainOf(const application::service::Assembly& whole);
        void tellLayersChanged();
        // Records the scene before an edit (see History::record()).
        void recordEdit(std::string mergeKey = {});
        // Puts the scene in a state undo/redo handed back: removes the models
        // it doesn't have, puts back those it has, where they were.
        void               restoreState(const application::commands::History::State& state);
        void               restoreModel(const application::commands::History::State& state, std::size_t index);
        [[nodiscard]] bool canUseHistory() const;

        // A click (not a drag) at point; toggle = Cmd/Ctrl held.
        void handleClick(const wxPoint& point, bool toggle);
        // The arrow of the cutting plane is dragged to that point.
        void dragCutPlane(const wxPoint& point);
        // The one that says what a press does: on the arrow of the cutting plane, or elsewhere.
        void showCursor(bool overCutArrow);
        // The brush (see SetPaintTool()): shows it under the mouse, and a
        // stroke from the press on a model to the release.
        [[nodiscard]] const application::service::PaintTool* brush() const noexcept; // null unless it is the tool
        void                                                 hoverBrush(const wxPoint& point);
        bool                                                 beginStroke(const wxPoint& point);
        void                                                 continueStroke(const wxPoint& point);
        void                                                 endStroke();
        void                                                 fillAt(const wxPoint& point);
        // Whether none of these files exists, or the user has them replaced.
        bool mayReplace(const std::vector<std::filesystem::path>& files);
        // Starts painting a model: an undo step, if it changes anything.
        void submitPaint(application::service::ModelId id, application::tasks::Task task);
        // Changes the size of these models with a task made for them: an undo step.
        void submitScaling(const std::vector<application::service::ModelId>& ids, application::tasks::Task task);

        // Puts what SetLoadTool() says at that point of a model; does nothing beside them.
        void placeLoad(const wxPoint& point);
        // Those of a model changed: draws them, and tells on_loads_changed_.
        void onLoadsChanged(application::service::ModelId id);
        // Has the strain of a model worked out again, soon: more may change.
        void outdateStrain(application::service::ModelId id);
        // What is inside of models, as they are to be printed.
        [[nodiscard]] geometry::section::Core coreOf() const;
        void                                  updateStrain();
        void                                  updateStrainOf(application::service::ModelId id);
        // Redraws the highlights and tells on_selection_changed_.
        void               onSelectionChanged();
        [[nodiscard]] bool isSelectable(int modelIndex) const;
        // The models a target stands for (see setTransform()).
        [[nodiscard]] std::vector<application::service::ModelId> targetIds(int targetIndex) const;
        // Has the forces on a model follow it to another size, and its strain worked out again.
        void onScaled(application::service::ModelId id, const application::service::Linear& how);
        // The ids of the models at these indices (unknown ones left out).
        [[nodiscard]] std::vector<application::service::ModelId> idsOf(const std::vector<int>& modelIndices) const;
        void                                                     splitModel(application::service::ModelId id, const application::tasks::SectionOptions& options, const SplitCallback& done);
        // The parts are in the scene: shows them where they go, and keeps their strain.
        void onParts(const application::tasks::SectionReport& report, const application::service::Placement& before, bool isLaidOut);
        // How what a split gave comes to its place, from where the model was (see Viewer::glide()).
        [[nodiscard]] std::vector<Glider> glidersOf(const application::tasks::SectionReport& report, const application::service::Placement& before, bool isLaidOut) const;
        // No longer shown as being split.
        void endSplitting(application::service::ModelId id, bool isDone);

        // Whether the user wants all animations, or few (see kAnimationsSetting).
        [[nodiscard]] static bool isAnimated();
        void                      startAnimating();
        void                      onIdle(wxIdleEvent& event);
        void                      animate();

        // The mesh precision setting changed: offers to convert the loaded
        // meshes stored the other way.
        void onPrecisionChanged(const std::string& value);
        // B-Reps on import turned on: offers to convert the loaded models
        // that have none.
        void onComputeBRepChanged(const std::string& value);
        // Asks whether to apply an import setting to `models` loaded models.
        bool confirmConvertLoaded(LoadedModelsQuestion question, std::size_t models, const wxString& message);

        // Commits a gizmo drag position (kSelectionTarget: the group's
        // offset), or previews it while a task still changes the model (see
        // pending_drags_).
        void dragGizmoTo(int modelIndex, const application::service::Transform& transform);
        void dragModelTo(application::service::ModelId id, const application::service::Transform& transform);
        // Queues a move (see queued_moves_).
        void submitMove(application::service::ModelId id, const application::service::Transform& transform);
        // Where a model will be once what is queued on it ran: a previewed
        // drag, else its last move still waiting, else its placement now.
        [[nodiscard]] application::service::Transform latestTransform(application::service::ModelId id) const;
        // The selected models' placements and centre, taken anew (offset back
        // to zero) on every selection change.
        void               resetGroup();
        [[nodiscard]] bool isGroup() const noexcept;
        // Ends a gizmo drag: a previewed position becomes a queued move.
        void releaseGizmo();

        void onPaint();
        void onSize(wxSizeEvent& event);
        void onMouseDown(wxMouseEvent& event);
        void onMouseUp(wxMouseEvent& event);
        void onMouseMove(wxMouseEvent& event);
        void onMouseWheel(wxMouseEvent& event);
        void initializeViewer();
        void showAdoptedModels();

        // Declared before viewer_, which holds a reference to both.
        application::service::SceneService scene_;
        application::service::ModelLoads   loads_;
        std::unique_ptr<wxGLContext>       context_;
        wxGLCanvas*                        canvas_ = nullptr;
        std::unique_ptr<Viewer>            viewer_;
        bool                               initialized_    = false;
        bool                               rotating_       = false;
        bool                               panning_        = false;
        bool                               gizmo_dragging_ = false;
        bool                               gizmo_recorded_ = false; // this drag's undo step is recorded
        bool                               cut_dragging_   = false; // the cutting plane, by its arrow
        bool                               over_cut_arrow_ = false; // the mouse is
        wxPoint                            last_mouse_position_;
        // Where the left button went down, and whether its release would
        // still be a click (it hasn't moved further than a few pixels).
        wxPoint                                            press_position_;
        bool                                               click_pending_ = false;
        std::function<void(bool)>                          on_model_state_changed_;
        std::function<void()>                              on_gizmo_changed_;
        std::function<void()>                              on_assembly_changed_;
        std::function<void()>                              on_layers_changed_;
        std::function<void()>                              on_selection_changed_;
        std::function<void()>                              on_background_clicked_;
        std::function<void(application::service::ModelId)> on_model_clicked_;
        application::service::Selection                    selection_;
        // Last gizmo drag position on each model a task is still changing:
        // only previewed, queued as a move on mouse up.
        std::map<application::service::ModelId, application::service::Transform> pending_drags_;
        // Last move submitted for each model; it may still wait behind a task.
        std::map<application::service::ModelId, application::service::Transform> queued_moves_;

        // The group kSelectionTarget moves: where its models were and its
        // centre when the selection changed, and the offset applied since.
        struct Group
        {
            std::vector<std::pair<application::service::ModelId, application::service::Transform>> start;
            std::array<double, 3>                                                                  pivot{};
            application::service::Transform                                                        offset;
        };

        struct LoadToolState
        {
            application::service::LoadTool       tool      = application::service::LoadTool::None;
            application::service::ForceDirection direction = application::service::ForceDirection::Down;
            double                               newtons   = 0.0;
        };

        // What SetPaintTool() gave, and the stroke being made with it.
        struct Painting
        {
            std::optional<application::service::PaintTool> tool;
            std::shared_ptr<application::service::Stroke>  stroke;
            application::service::ModelId                  model = 0;
            wxPoint                                        at; // where the mouse was last
            application::service::Vec3                     on; // and on the model
        };

        // What ShowStrain() asked for, and where it stands.
        struct StrainState
        {
            bool                                                                      isShown = false;
            bool                                                                      weight  = false;
            StrainCallback                                                            done;
            std::set<application::service::ModelId>                                   outdated; // to be worked out when timer_ rings
            std::set<application::service::ModelId>                                   known;    // the models there were last time
            std::map<application::service::ModelId, application::tasks::TaskId>       running;
            std::map<application::service::ModelId, application::tasks::StrainShades> ofParts; // from splits, as assembled; kept for redo

            // The last of each split model, and what it was for.
            struct Whole
            {
                std::vector<application::service::ModelId> parts;
                application::service::Loads                loads;
                geometry::section::Core                    core;
                application::tasks::StrainReport           report;
            };

            std::map<application::service::ModelId, Whole> wholes; // by their first part
        };

        struct Splitting
        {
            application::service::ModelId                        model = 0;
            application::tasks::TaskId                           task  = 0;
            std::shared_ptr<application::service::SplitProgress> progress;
        };

        // What PreviewLayers() is waiting for.
        struct Slicing
        {
            std::vector<application::service::ModelId> models;
            application::tasks::TaskId                 task = 0;
        };

        Group                                                         group_;
        std::shared_ptr<Slicing>                                      slicing_;
        std::vector<Splitting>                                        splitting_;
        wxTimer                                                       animation_timer_;
        std::chrono::steady_clock::time_point                         animated_at_; // last
        FramePace                                                     pace_;
        LoadToolState                                                 load_tool_;
        PickCallback                                                  picked_; // what SetPickTool() gave
        std::function<application::service::PrintSettings()>          print_settings_;
        Painting                                                      painting_;
        StrainState                                                   strain_;
        application::tasks::SplitHistory                              splits_; // those whose parts are there, or may be again
        wxTimer                                                       strain_timer_;
        std::function<void()>                                         on_loads_changed_;
        std::function<void(const application::service::Vec3&)>        on_cut_plane_dragged_;
        application::commands::History                                history_;
        std::optional<ModelsSnapshot>                                 adopted_;
        std::function<bool(LoadedModelsQuestion, std::size_t models)> confirm_convert_loaded_;
        std::function<bool(std::size_t files)>                        confirm_overwrite_;
        platform::settings::Subscription                              precision_subscription_;
        platform::settings::Subscription                              brep_subscription_;
        platform::settings::Subscription                              smooth_shading_subscription_;
        platform::settings::Subscription                              workshop_subscription_;
        application::service::BuildVolume                             printer_; // whose plate models are shown on

        // Lets background work post back to this panel only while it exists.
        struct Mailbox
        {
            std::mutex        mutex;
            ModelViewerPanel* panel = nullptr;
        };

        std::shared_ptr<Mailbox> mailbox_ = std::make_shared<Mailbox>();
        // Declared last, destroyed first: its tasks reference scene_ and viewer_.
        application::tasks::TaskManager tasks_;
    };
} // namespace ui::framework::occt
