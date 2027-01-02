# application/

The layer that translates a user action into a decision, without ever drawing anything on the screen.

## Contents

- `commands/` - a triggerable action (e.g., "Split Mesh", "Export STL"). Encapsulates undo/redo functionality if needed.
- `controller/` - receives events from `ui/` and decides which command or service to call.
- `service/` - reusable application logic called by controllers or commands (e.g., `ExportService`).
- `workflow/` - sequences of multiple commands/services for a complete scenario (e.g., import → validation → display).

## Current implementations

- `service/scene_service.hpp` - `SceneService`: the models currently open (name, `geometry::occt::Shape`, `geometry::occt::Transform`), in load order. Loading, stable `ModelId`s (never reused; `reserveId()` for a model a background import will add), unique display names (`cube.stl (2)`), per-model or all-model (`kAllModels`) placement, clearing, and STL export (`exportSTL()`: every model at its transform, with progress and cancellation, through a temporary file renamed on success). The single source of truth that `ui::framework::occt::ModelViewerPanel` only mirrors on screen.
- `service/scene_geometry.hpp` - the geometry types and helpers `ui/` works with (`Shape`, `Transform`, `MeshPickIndex`, `toTrsf()`, `placeInGroup()`, gizmo drag maths), re-exported under `application::service` so `ui/` never includes `geometry/` itself.
- `service/printer_catalog.hpp` - `PrinterCatalog`: the 3D printers of `assets/printers/catalog.json` with their build volume and default joint clearance (format: `docs/SECTIONING.md`, *The printer catalog*). `ChosenPrinter` is the one of the window, or just a size; `gcodeObstacle()` tells when it takes no G-code from here.
- `service/model_loads.hpp` - `ModelLoads`: the forces placed on the models and the points that hold them, each in its model's own coordinates, so they follow it; and the arrows and balls that show them. See `docs/SECTIONING.md`, *Forces and strain*.
- `service/cut_placement.hpp` - `CutPlacement`: a cutting plane as the user sets it (across an axis, at a position, tilted), the plane that makes, how far it can go, and the rectangle to draw. `crosses()` tells whether a plane goes through a model. See `docs/SECTIONING.md`, *Cutting by hand*.
- `service/shaping.hpp` - what models are shaped and put together with by hand (solids, joints, drills), and `measure()`. See `docs/EDITING.md`.
- `service/section_accelerator.hpp` - `SectionAccelerator`: the graphics processors doing the arithmetic of sectioning, when they are faster than the processor (setting `section.gpu`; `$SPLINTER3D_GPU` for comparisons). Same results to the last bit. See `docs/SECTIONING.md`, *Graphics cards*.
- `service/assembly_guide.hpp` - `assemblyGuide()`: the pages of the PDF guide that tells how to put split models back together, from the `AssemblyPlan` a split leaves. Its texts are read beforehand, on the UI thread (`GuideTexts`). See `docs/SECTIONING.md`, *The assembly guide*.
- `service/assembly_motion.hpp` - `AssemblyMotion`: where each part of a split model is at any time of it going back together, and `assembly_show.hpp` - `AssemblyShow`: several on one timeline, played, paused or dragged. `part_colours.hpp` has the colours they share with the guide. See `docs/SECTIONING.md`, *The assembly animation*.
- `service/split_progress.hpp` - `SplitProgress`: the cuts and joints of a split under way, written by its threads and read by the view. See `docs/SECTIONING.md`, *Watching a split*.
- `service/length_unit.hpp` - lengths in millimeters, centimeters, meters, inches and feet, and reading them from a text.
- `service/paint.hpp` - `Paint`: the colour of each triangle of a model, a value whose copies share what they have in common; and what the Paint tool is set to. See `docs/PRINTING.md`.
- `service/print_settings.hpp`, `service/print_file.hpp` - how to print models, in the words of each slicer; `platesFor()` puts them on plates and `writePrintFile()` writes one as a 3MF file; `service/gcode_file.hpp` slices one (`slicePlate()`) and writes its layers as G-code (`writeGcode()`). See `docs/PRINTING.md`.
- `service/layer_preview.hpp` - `SlicedPrint`: models, sliced, with the triangles their layers are drawn with (`meshOf()`). See `docs/PRINTING.md`, *Looking at the layers*.
- `service/workshop.hpp` - which workshop suits the models there are, and where they are in it (`workshopFor()`, `seatOf()`). See `docs/WORKSHOP.md`.
- `commands/history.hpp` - `History`: undo/redo as the scene states before each edit (models with ids, names, shapes, paint and placements, but no B-Rep; and visibility). A step merges with the previous one when it has the same merge key and comes within `kMergeWindow` (a burst of edits to one model's fields); at most `kLimit` steps. `ModelViewerPanel` records imports, moves (a gizmo drag is one step), scaling, edits, strokes of paint, removals, duplications, splits, unions and clearing, and restores a state by removing the models it lacks and putting back the others at their index (`SceneService::insert()`), with their ids and names.
- `workflow/batch_runner.hpp` - `BatchRunner`: runs a JSON script of `open` / `transform` / `scale` / `paint` / `section` / `cut` / `union` / `strain` / `export` / `export_parts` / `export_print` / `assembly_guide` / `clear`... steps against a `SceneService`, through the same tasks as the GUI (run inline). Used by `splinter3D --batch` and the end-to-end tests (format: `tests/README.md`, *Batch mode*).
- `tasks/` - background tasks, so the UI never waits on a model operation:
  - `task.hpp` - `Task`: a name, the models it reads and writes, and three steps: `prepare()` (UI thread: checks its models still exist, snapshots them), `work(TaskContext&)` (on the `platform::threading::Dispatcher` pool) and `apply()` (UI thread: commits). `TaskSnapshot` is what a card shows.
  - `task_context.hpp` - `TaskContext`: progress (or an indeterminate status) and cancellation for running work; `progressRange()` hands both to OCCT algorithms (through `geometry::occt::ProgressReporter`: `application/` includes no OCCT header).
  - `task_manager.hpp` - `TaskManager`: FIFO per model (a task waits for earlier unfinished writes to its models; reads snapshot, so they never block later writes), "waiting for workers" when the Dispatcher is full, cancel/dismiss, progress at most every 50 ms, `cancelAllAndWait()` for shutdown. With no poster it runs everything inline (batch). A task without work on free models (move, remove) applies inside `submit()`, without a card.
  - `model_tasks.hpp` - `importTask` / `exportTask` / `moveTask` / `removeTask` / `clearTask`, and `convertTask` ("Convert <model>": builds and caches `Model::brep`). Operations that need real topology use `submitWithBRep()` (queues one conversion per unconverted model ahead of them) and `requireBRep()` in their `prepare()` ("could not be converted" after a cancelled conversion). They commit through a `SceneEditor` (`scene_editor.hpp`): the viewer implements it to keep its presentations in step; `SceneServiceEditor` changes the `SceneService` only.
  - `section_tasks.hpp` - `sectionTask()` ("Split <model>": replaces a model with parts that fit a printer, held together by joints, and reports what it did; "Cut <model>" along a plane of the scene, if the options have one) and `exportPartsTask()` (each model to its own STL file, all or none). The geometry is `geometry::section::sectionMesh()`, given the Dispatcher's `parallelFor`, progress and cancellation through its `Monitor`. See `docs/SECTIONING.md`.
  - `union_tasks.hpp` - `unionTask()` ("Unite N models": replaces models with the boolean union of them, `geometry::section::unite()`). See `docs/SECTIONING.md`, *Uniting models*.
  - `split_history.hpp` - `SplitHistory`: the assembly plans of the splits whose parts are still in the scene, which is what the assembly guide is about. Undo, redo and cutting parts again all follow from the models there are.
  - `strain_tasks.hpp` - `strainTask()` ("Strain in <model>": works out how strained a model is by its loads, and what to draw it with to show it; changes nothing), and `assemblyStrainTask()`, the same for the parts of a split model and their joints, once assembled.
  - `scale_tasks.hpp` - `scaleTask()` ("Scale <model>": makes the meshes of models larger or smaller, together) and `mirrorTask()`.
  - `edit_tasks.hpp` - shaping models and assembling them by hand: `solidTask()`, `combineTask()`, `drillTask()`, `groundTask()`, `turnTask()`, `fitTask()` and `jointTask()`. Each tells how it ended (`EditReport`), with the reason if it failed. See `docs/EDITING.md`.
  - `paint_tasks.hpp` - `strokeTask()` and `fillTask()` ("Paint <model>"), and `PaintTransfer`, which gives the parts of a split, or a union, the paint of what they were made from.
  - `print_tasks.hpp` - `printTask()` (writes 3MF files, or slices to G-code: one file for each plate, all or none); `sliceTask()` ("Slice <model>", to look at the layers) and `gcodeTask()`, which writes what that gave.
  - `guide_tasks.hpp` - `assemblyGuideTask()` ("Write <file>": the assembly guide of split models). It keeps their plans, so it needs none of them to still be open.

All of these are unit-tested without any window (`tests/unit/application/`).

## Purpose of this layer

In the old structure, logic was scattered between `Gui/states/` and the panels themselves-the UI both made decisions *and* handled display. Here, `ui/` simply calls `application/`, which in turn calls `geometry/`, `rendering/`, and `platform/` via `core/`. This allows the logic to be tested without instantiating a single window.

## Dependency rule

`application/` may depend on `core/`, `geometry/`, `rendering/`, and `platform/`. It must never include a header from `ui/`.
