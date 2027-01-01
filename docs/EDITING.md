# Shaping and assembling by hand

The **Shape and assemble** page of the side dock (the box with a plus, or `Ctrl+E`) changes models with a few simple tools, and puts parts together where you want them, with the joints you want. To have a model split and joined for you, see [Sectioning](SECTIONING.md).

- [Clicking a model](#clicking-a-model)
- [Putting parts together](#putting-parts-together)
- [Joints by hand](#joints-by-hand)
- [Shaping](#shaping)
- [Measuring](#measuring)
- [How it works](#how-it-works)
- [Limits](#limits)
- [Where the code is](#where-the-code-is)

Most of it is done with a tool: turn it on, then click on the models in the 3D view. It stays on for the next click. `Escape`, another tool or leaving the page turns it off, and clicks select models again. What to click next, and what went wrong if something did, is written under the tool.

Every change is an undo step. A model that is changed stays the same one: its name, place, colours and forces are kept.

## Clicking a model

A click on a model in the 3D view selects it, and opens a menu of what can be done with it:

- **Hide** it, or **Show only** it. A hidden model can't be clicked: while there are some, the menu of any other has **Show**, with their names, and **Show all**. If all of them are hidden, the eyes of the *Models* page bring them back.
- **Zoom in on it**.
- **Move**, **Rotate**, **Scale** and **Paint** open these tools on it.
- **Shape and assemble** and **Split for printing** open these pages, which then act on it.
- **Duplicate** and **Delete**, as on the *Models* page: you are asked how many, or whether you are sure.

Click elsewhere or press `Escape` to close it; the model stays selected. Dragging turns the view as always, and `Ctrl`+click adds models to the selection without opening anything. While a tool is on, clicks are for that tool, and there is no menu either.

*Settings > Viewer > Menu when a model is clicked* turns it off: a click then only selects.

## Putting parts together

Turn on **Put two sides together**, click a side of the part to move, then the side of the other part it goes against. The first part turns over and moves for the two to lie flat against each other.

- **Two halves of a cut go back exactly** where they came from, whichever of the sides the cut left is clicked. So does anything whose two sides have the same outline.
- **Otherwise** the part is turned as little as possible, and the middle of its side goes where you clicked. **Turn it by 90°** then turns it on the spot, and the *Move* and *Rotate* tools do the rest.
- Outlines that look the same several ways, such as a square, fit in several ways: the one that turns the part the least is taken. **Turn it by 90°** goes through the others.

Both parts are selected afterwards, ready for joints.

## Joints by hand

Select two parts that touch, turn on **Place joints**, and click where a joint goes. Each click makes it in **both parts at once**, around the same axis: whatever the parts look like, what sticks out of one goes into the other.

**Click on** says which of the two parts is clicked; it is the one that gets the peg. The other is not drawn meanwhile, so that you see where they touch. It is still there, and comes back with the tool off.

| Kind | In the part clicked | In the other part |
| --- | --- | --- |
| Round peg and hole | A peg, narrower at its tip | A hole |
| Square peg | The same, which can't turn: one is enough to keep parts straight | A square hole |
| Separate dowel | A hole | A hole; the dowel is added to the scene, where it goes |
| Magnets | A pocket | A pocket |

- **Width** is across; for a square peg, from corner to corner. **Length** is how far it goes into the other part; for a dowel, into each of them; for a magnet, its thickness.
- **Clearance** is the gap on each side: 0.2 mm suits most filament printers. Magnets get half of it, to stay in. Holes are 0.5 mm deeper than the peg, for glue and dust; pockets are only as deep as the magnet and the clearance.
- It is refused, and nothing changes, if the parts don't touch there, or if less than 1.6 mm of material would be left around the hole. Move away from the edge, or make it smaller.

These joints are where you put them: unlike those of a [split](SECTIONING.md#joint-types), nothing checks that they are strong enough. To see what the whole bears, use [forces](SECTIONING.md#forces-and-strain) before cutting.

The assembly guide and animation are about what the *Split* page cut. Parts of it can be given joints by hand, but the guide doesn't mention these.

## Shaping

- **Add a shape**: a box, cylinder, cone, sphere or tube of the size you give, standing beside the other models. Something to start from, or to take out of a model.
- **Subtract the others** takes the other selected models out of the one named under *Change*. **Keep what is in all** leaves only what they have in common. The others go, unless **Keep the others** is ticked. To make one model of several, use [Unite](SECTIONING.md#uniting-models) on the models page.
- **Drill holes**: a round hole straight into the side you click, as deep as you say or all the way through.
- **Lay a side flat** turns a model for the side you click to lie on the ground, which is often the best way to print it.
- **Mirror X**, **Y**, **Z** turns the selected models into what a mirror would show: a left hand for a right one. Forces on them keep their direction.

## Measuring

**Measure between two points**: the distance, how much of it goes along each axis, and the angle between the two sides clicked: 0° if they are parallel, whichever way they face. It stays on the page once the tool is off.

## How it works

Everything is done on the triangles of the models, as for splitting: no exact B-Rep is needed, so scanned models of millions of triangles work too.

**Subtracting and intersecting** use the method of [uniting](SECTIONING.md#uniting), which counts how many times each solid goes around every piece of the two surfaces. What is kept, and which way around, is all that changes (`combine()` in `unite.hpp`). The result is closed by construction, even where sides lie exactly on one another. Drilling subtracts a cylinder that starts a little above the surface.

**Two sides** are compared by their outlines (`face_fit.hpp`). All the triangles in the plane clicked are gathered, and the edges that only one of them has are the outline. One is laid on the other, middle to middle, and turned in 2° steps, then finer, until the points along both are closest. Under 2 % of their size on average, they are the same outline, and the longest edges are lined up. If the whole plane doesn't match, the one side clicked is tried; if that doesn't either, they only touch.

**A joint by hand** (`hand_joint.hpp`) is one shape along the line that leaves the surface where it was clicked: united with one part, and subtracted from the other once grown by the clearance. Before that, `isSolidAround()` looks for any triangle within the room it needs, in each part. There must be none, and the middle must be inside. That one test also finds parts that don't touch, walls that are too thin and joints that would run into one another.

**The tasks** (`edit_tasks.hpp`) run in the background like all others. A point that was clicked is kept on its model, so it is right even if the model moves before its turn comes.

## Limits

- Their surface must be closed, but for holes too small to matter, except to move, turn, mirror or measure.
- Joints go straight out of the surface that was clicked. On a curved surface, they go in where you clicked, but the surfaces around them only touch if the parts do.
- There are no sketches, fillets, chamfers, threads or parametric history: it is for preparing prints, not for replacing a CAD program.
- Magnets need a drop of glue, and nothing tells which way around they go: try them together first.

## Where the code is

| File | Role |
| --- | --- |
| `src/geometry/section/solids.hpp` | The shapes, and the holes drilled |
| `src/geometry/section/unite.hpp` | `combine()`: one solid without another, or what both have |
| `src/geometry/section/face_fit.hpp` | Flat sides, and how one goes against another |
| `src/geometry/section/hand_joint.hpp` | A joint in two parts at once |
| `src/application/service/shaping.hpp` | What the page is set to; measuring |
| `src/application/tasks/edit_tasks.hpp`, `scale_tasks.hpp` | The tasks; mirroring |
| `src/ui/panels/edit_panel/` | The page |
| `src/ui/menus/menu_model/` | The menu of a model that was clicked; `MainWindow::OfferActions()` opens it |
| `src/ui/framework/occt/model_viewer_panel.hpp` | `Edit()`, `SetPickTool()`, `ShowPoints()`, `SetAside()` |

Tests: `tests/unit/geometry/section_edit_test.cpp`, `tests/unit/application/edit_tasks_test.cpp`, `tests/integration/ui/edit_panel_test.cpp`, and cases in `model_viewer_panel_test.cpp` and `main_window_test.cpp`.
