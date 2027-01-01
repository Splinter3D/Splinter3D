# Printing: size, colours, 3MF files and G-code

From a model to a file your slicer opens with everything in it, or to the G-code your printer follows: the size you want, the colours you painted, and how to print it.

- [Choosing the printer](#choosing-the-printer)
- [Giving a model its size](#giving-a-model-its-size)
- [Painting](#painting)
- [Saving 3MF files](#saving-3mf-files)
- [Slicing here](#slicing-here)
- [Looking at the layers](#looking-at-the-layers)
- [In a script](#in-a-script)
- [How painting works](#how-painting-works)
- [What is in the files](#what-is-in-the-files)
- [How slicing works](#how-slicing-works)
- [Limits](#limits)
- [Where the code is](#where-the-code-is)

## Choosing the printer

Pick it in the list at the right of the toolbar, above the 3D view. There is **one printer for the whole window**: [splitting](SECTIONING.md), the plates 3MF files are made for, slicing here and the plate of the [workshop](WORKSHOP.md) all go by it, and it is remembered.

The button under the list tells its **build volume**. Press it to change the width, the depth, the height, or to make the bed round: the printer is then a *Custom size*, which is also the first in the list, for printers that are not in the [catalog](SECTIONING.md#the-printer-catalog).

The size is all that comes from the catalog. The nozzle, the filament and the temperatures are those of the **Print** page.

## Giving a model its size

The **Scale** tool of the toolbar shows how large the target is along X, Y and Z. Type the size you want: the other two follow, unless **Keep proportions** is off. Sizes are in millimeters, centimeters, meters, inches or feet, whichever you pick; the last one is remembered. Or type how many **percent** of the size it came in it should be.

- The target is what is selected, one model, or all of them, picked in the same drop-down list as for moving and rotating. Several models are scaled together: they keep their places among one another.
- The middle of what they stand on stays where it is.
- Undo brings the former size back in one step.

The mesh itself is changed, so all that comes next works at that size: splitting, joints (a peg is as thick as it has to be, whatever the scale), strain, exports. STL files have no unit; they are taken to be in millimeters, as slicers do.

## Painting

The **Paint** tool colours models by clicking on them in the 3D view. Pick one of the ten common filament colours, **Other colour...** for any other, or the **eraser**; then what a click colours:

| | |
| --- | --- |
| **Brush** | What is under a round brush, as it is dragged. A circle on the model shows how wide it is; its size is in millimeters. Nothing comes through to the other side of a thin wall. |
| **Up to the edges** | The whole surface around the click, until an edge: where it turns by more than 30 degrees |
| **Whole model** | All of it |

While the brush is on, dragging over a model paints it; dragging beside it still turns the view, and the middle button and the wheel still move and zoom it. Each stroke is one step for undo. **Remove all paint** takes it off the selected models, or off every one.

Paint stays on what it was put on, whatever happens next: moving, scaling, duplicating, splitting (each part keeps its colours; the cut faces and the joints, which are new, have that of the inside), uniting.

## Saving 3MF files

The **Print** page of the side dock (the printer) saves the selected models, or every shown one if none is selected, as 3MF files.

1. Pick your **slicer**. Each has its own words for colours and settings, so the file is written for one: *PrusaSlicer*, or *Bambu Studio, OrcaSlicer*. *Any other* writes only what the standard has: shapes, names and colours.
2. Choose the **quality**: layer height, walls, infill and its [type](#infill-types), supports, brim.
3. Leave **Set them up too** off if your slicer already knows your printer: what you chose applies to the models, and the printer, the filament and their temperatures stay those of the slicer. Turned on, the file also replaces those, with the size of the bed, the nozzle, the filament and its temperatures. It then also replaces the code prints start with, which the slicer's own profile of your printer usually does better.
4. **Save 3MF...**

Models are put on plates of the [printer](#choosing-the-printer) of the window, down on the bed, and there is **one file for each plate**: `dragon - plate 1.3mf`, `dragon - plate 2.3mf`... Models that lie next to each other and fit one plate together stay as they are. What a split laid out on several plates is laid out again, as tightly as rows allow.

Every choice is kept for the next time.

## Slicing here

Pick **Splinter3D (G-code, ready to print)** as the slicer in the same page, and the button becomes **Slice and save G-code...**: no other program is needed. Put the file on the printer's card, or send it with the printer's own page.

- It is for printers with a **Marlin, Klipper or RepRap** firmware, fed with 1.75 mm filament. **Bambu Lab and UltiMaker printers expect files of their own, and resin printers have no use for it**: the page says so when one of those is picked. Save a 3MF file for their own program instead.
- The nozzle, the filament and the temperatures are always those of the page; the bed is that of the [printer](#choosing-the-printer) of the window. Layers can be at most 80% as high as the nozzle is wide.
- Once done, the page tells about how long it takes and how much filament. It also warns when over 1% of the models is **thinner than a line of plastic** (0.45 mm with a 0.4 mm nozzle): that is not printed. Make the model larger, or its walls thicker.
- It prints in **one filament**: paint is not used.

**Look at the [layers](#looking-at-the-layers), and stay by the printer for the first ones of the first print.** The start code heats, homes and prints a line around the models; it does not level the bed.

## Infill types

**Infill type**, under how full the inside is, chooses the lines drawn there. It applies to what is sliced here, and is written in 3MF files for PrusaSlicer, Bambu Studio and OrcaSlicer, which have the same ones.

| Type | What it looks like | How stiff at 20 %, upright | Sideways |
| --- | --- | --- | --- |
| Lines | One way on a layer, across it on the next. Quick, little else | 4 % | 5 % |
| Grid | Squares, the same on every layer | 19 % | 5 % |
| Triangles | The same with triangles: the stiffest on the whole | 19 % | 7 % |
| Cubic | Cubes that stand on a corner: about as stiff from everywhere | 7 % | 8 % |
| Honeycomb | Hexagons: stiff upright, soft from the sides | 19 % | 1 % |
| Gyroid | Waves that turn from one layer to the next: about as stiff from everywhere, and no two lines cross on a layer | 7 % | 6 % |
| Concentric | Follows the walls. For soft parts that bend; hardly holds them together | 20 % | 4 % |

The last columns are over solid plastic, and worked out from where the lines are, not measured ([how](SECTIONING.md#strain-and-the-strength-of-joints)). [Show strain](SECTIONING.md#forces-and-strain) uses it. **Walls count for much more than infill** in what bends: one more wall is often the better use of the plastic.

## Looking at the layers

**Preview layers**, beside the button that saves, slices the models and shows what would be printed in their place, in the 3D view: every line, as wide and as high as its plastic. It runs in the background, and the page then tells how long printing takes.

- The line under the view goes from one **layer** to another: drag it, or use the arrows, Page Up and Page Down (ten layers), Home and End. The layer it is at is bright, those under it darker, and those above are hidden.
- Colours tell what each line is for; the bar says which is which. Infill should have something under it, and what hangs in the air should be a bridge, or have supports.
- If the models take several **plates**, pick which one to look at.
- **All objects**, beside it, lists what is on the plate: click one to see it alone, others to add them, and one that is ticked to leave it out. What goes around several at once, such as a skirt, shows with all of them only.
- **Save G-code...** in the bar writes what was sliced, without doing it again: every plate, with all that is on it, whatever is shown. So does the button of the page meanwhile.

The preview goes as soon as it is no longer what would be printed: when a model is moved, changed, hidden or another one selected, when a setting or the printer changes, and when a tool is opened. The cross closes it.

Moves without plastic, between lines, are not shown.

## In a script

[Batch mode](../tests/README.md#batch-mode) has the same as steps:

```json
{
  "steps": [
    { "open": "dragon.stl" },
    { "scale": { "height": "12 cm" } },
    { "paint": { "colour": "#43A047" } },
    { "paint": { "colour": "#FDD835", "reach": "brush", "at": [10.5, -32, 88], "diameter": 6 } },
    { "section": { "printer": "prusa-mk4s" } },
    { "export_print": { "to": "out/dragon.3mf", "printer": "prusa-mk4s", "layer": 0.15, "supports": true } }
  ]
}
```

| Step | Key | Value |
| --- | --- | --- |
| `scale` | `percent` | Of their size now |
| | or `width` (X), `depth` (Y), `height` (Z) | Millimeters, or a text with a unit: `"12 cm"`, `"4.5in"`. With one, the others follow; with two, the last stays as it is |
| | `target` | A model index, or `"all"` (the default), scaled together |
| `paint` | `colour` | `"#RRGGBB"`, or `"none"` to take the paint off |
| | `reach` | `"model"` (the default), `"face"`, up to the edges around a point, or `"brush"`, in a ball around it |
| | `at` | That point, in the scene, on the model: `[x, y, z]` |
| | `diameter` | Of the brush, in millimeters: 10 by default |
| | `target` | As for `scale` |
| `export_print` | `to` | The file; with several plates, what theirs are named after |
| | `slicer` | `"prusaslicer"` (the default), `"bambustudio"` (OrcaSlicer too), `"any"`, or `"splinter3d"` to slice here: `to` is then a `.gcode` file |
| | `printer`, or `volume` and `bed` | Whose plates they are put on, as for [`section`](SECTIONING.md#in-a-script) |
| | `layer`, `walls`, `infill`, `supports`, `brim` | 0.2 mm, 3, 20 %, `false` and `false` by default |
| | `infill_pattern` | `"line"` (the default), `"grid"`, `"triangles"`, `"cubic"`, `"honeycomb"`, `"gyroid"` or `"concentric"` |
| | `material` | `"PLA"`, `"PETG"`, `"ABS"`, `"ASA"` or `"TPU"`: sets up the printer and the filament too, with `nozzle` (0.4 mm), `temperature` and `bed_temperature` |

## How painting works

A `Paint` (`application/service/paint.hpp`) is a byte for each triangle: the number of a colour, 0 for none. The bytes are in chunks that copies share, so each step of undo keeps the paint as it was for the price of the few chunks that changed, on a model of any size.

**The brush** (`geometry/paint/stroke.hpp`). A triangle is covered if its middle is within the ball the brush is. On a fine mesh that is all there is to it. On a coarse one, the side of a box being two triangles, those would be much larger than the brush; so the ones its edge goes through are cut in two, again and again, until what is covered looks round. Whether an edge is cut depends on that edge alone, whichever of its two triangles it is looked at from: the surface stays exactly where it was, and as closed as it was. What faces away from the eye is left out.

Finding the triangles takes the same tree as clicks (`MeshPickIndex`), so a dab costs what it covers, however large the model. What the brush covers is drawn over the model as it moves, and the model itself takes the colour when the button is let go, as a task.

**Up to the edges** (`geometry/paint/surface.hpp`) goes from a triangle to its neighbours as long as the surface turns by less than 30 degrees from one to the next: a curve drawn with triangles is one surface, the corner of a box is an edge.

**After a split or a union**, the triangles are others. Each takes the colour of the one it lies on in the models as they were, found with the same tree (`PaintTransfer`); those that lie on none, the cut faces and the joints, have none, unless the model was painted all over: then its most common colour.

## What is in the files

A 3MF file is a zip of XML files; both are written here, without a library (`rendering/document/zip.hpp`). Large models are written and compressed on all threads, in blocks, the file being the same whatever their number.

| File | What it has | For |
| --- | --- | --- |
| `3D/3dmodel.model` | The models, in millimeters, down on the bed. The colours are `basematerials` of the [3MF core specification](https://github.com/3MFConsortium/spec_core), which every reader knows | All |
| | On each painted triangle, the filament in the slicer's own words as well: `slic3rpe:mmu_segmentation` or `paint_color` | PrusaSlicer, Bambu |
| `Metadata/Slic3r_PE_model.config`, `Metadata/model_settings.config` | Name, filament and quality settings of each model | PrusaSlicer, Bambu |
| `Metadata/Slic3r_PE.config`, `Metadata/project_settings.config` | The printer and the filaments, if **Set them up too** is on | PrusaSlicer, Bambu |

Each colour is a filament, in the order they are met. What is not painted is orange, as on screen: change that filament's colour in the slicer to what you print with. Slicers take 16 filaments at most; more colours become the nearest of those.

To add a slicer: a name in `Slicer`, its words for settings in `print_settings.cpp` and for painting in `print_file.cpp` (`wordsOf()`).

## How slicing works

The code is ours, on top of [Clipper2](https://github.com/AngusJohnson/Clipper2) for what polygons share and for moving their edges. Clipper2 has the Boost licence, so Splinter3D stays under the MIT one; the engines of PrusaSlicer, OrcaSlicer and Cura would have made it AGPL.

1. **Slices** (`geometry/slicing/slices.hpp`). The mesh is repaired, then cut halfway up each layer. Triangles that share an edge are cut at the same point of it, so the pieces are put end to end by the edges they come from, without comparing places. Gaps are closed with straight lines, and what overlaps becomes one.
2. **Walls** (`toolpaths.hpp`). Lines along the edge, each one line further in; the outer one last, for a cleaner surface. Where there is no room for a line on each side, the two share the plastic there is room for. They all start at the back.
3. **The inside** (`fill.hpp`). What is within 0.8 mm of the top or the bottom of the model, straight up or down, is solid; the rest has lines further apart, in the [pattern](#infill-types) chosen (`infill.hpp`). Where its lines are depends on the height and on nothing else, so each layer stands on the one before. A gyroid is where `sin x cos y + sin y cos z + sin z cos x = 0`, worked out at the height of each layer. What is over nothing is a bridge: its lines go the shortest way across.
4. **Supports** go under what leans out by more than 45 degrees, down to the bed or to the model. They stay 0.6 mm beside the model and one layer below what they hold, to break off.
5. **G-code** (`application/service/gcode_file.hpp`). Each kind of line has its speed, lowered when the filament can't melt that fast, on the first layer, and on layers too small to cool. The filament is pulled back and the nozzle lifted before longer moves. Lines are marked as PrusaSlicer marks them, so G-code viewers show walls and infill in their colours.

Layers are worked out on all threads; the file is the same whatever their number.

**The preview** (`application/service/layer_preview.hpp`) draws each line as a small roof, lit from both sides. All layers of a plate go to the graphics card once, and a plane hides those above the one looked at (`ui/framework/occt/layer_view.hpp`), so going through them is as quick on a large model as on a small one; only the layer on top is made again, more finely. Points a line hardly turns at are left out: closer than 0.02 mm to begin with, then more until the plate takes at most 700,000 points. That is for the drawing only: the G-code has them all. Lucy, 28 million triangles made 150 mm high, is sliced and shown in 4 s on the computer this was written on, and the next layer comes with the next pictures of the screen.

## Limits

- **No G-code was printed yet.** The tests check that it takes the volume of plastic of the model, stays on the bed and follows the order of things; not how the print looks.
- Slicing here is simpler than a dedicated slicer: no choice of speeds, no tree supports, no variable layers, no ironing, and filament is pulled back by 0.8 mm, which suits direct extruders better than long tubes.

- **No file was opened in a slicer yet.** They are written after what the source code of PrusaSlicer 2.8, Bambu Studio and OrcaSlicer reads, and the tests read them back. If yours refuses a file or ignores the settings, save for *Any other (colours only)* and set the quality there.
- Colours go to triangles, not to pictures on them: there are no gradients.
- The slicer decides which filament goes in which slot of a multi-material unit.
- Only the settings above are written. The rest is what your slicer is set to.
- What a file unpacks to is at most 4 GB: around 50 million triangles on a plate.

## Where the code is

| File | Role |
| --- | --- |
| `src/application/service/length_unit.hpp`, `src/application/tasks/scale_tasks.hpp` | Units, and scaling models |
| `src/application/service/paint.hpp`, `src/application/tasks/paint_tasks.hpp` | The colours of a model; painting it, and what becomes of its paint after a split |
| `src/geometry/paint/` | What a brush or a click covers, and where triangles came from |
| `src/application/service/print_settings.hpp` | What one can choose, in the words of each slicer |
| `src/application/service/print_file.hpp`, `src/application/tasks/print_tasks.hpp` | Putting models on plates, writing a 3MF file; the task that does it |
| `src/geometry/slicing/`, `src/application/service/gcode_file.hpp` | Slicing, and writing G-code |
| `src/application/service/layer_preview.hpp`, `src/ui/framework/occt/layer_view.hpp`, `src/ui/panels/layer_bar/` | The layers as they are drawn, the view of them, and the bar under it |
| `src/application/service/printer_catalog.hpp`, `src/ui/toolbars/printer_picker/` | The printers, and picking one |
| `src/rendering/document/zip.hpp`, `deflate.hpp` | Zip files, and their compression |
| `src/ui/toolbars/transform_toolbar/scale_panel.hpp`, `paint_panel.hpp` | The tools' fields |
| `src/ui/panels/print_panel/` | The page of the side dock |
| `src/ui/framework/occt/brush_overlay.hpp`, `mesh_presentation.hpp` | The brush as it goes, and models in their colours |
| `src/application/workflow/batch_runner.hpp` | The `scale`, `paint` and `export_print` steps |
