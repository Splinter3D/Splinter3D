# Sectioning: splitting models into printable parts

Sectioning cuts a model that is too large for a printer into parts that each fit, gives them joints to be put back together, turns every part to need as little support as possible, and writes an assembly guide. Tell it what the model has to bear, and the joints are made for it. You can also [cut where you choose](#cutting-by-hand), and [make one model of several](#uniting-models). This page explains how to use it, how it works and why, and how to extend it.

- [Using it](#using-it)
- [Cutting by hand](#cutting-by-hand)
- [Uniting models](#uniting-models)
- [Joint types](#joint-types)
- [Forces and strain](#forces-and-strain)
- [The assembly guide](#the-assembly-guide)
- [The assembly animation](#the-assembly-animation)
- [How it works](#how-it-works)
- [Why parts are not weak](#why-parts-are-not-weak)
- [Adding a joint type](#adding-a-joint-type)
- [The printer catalog](#the-printer-catalog)
- [Speed](#speed)
- [Graphics cards](#graphics-cards)
- [Limits](#limits)
- [Where the code is](#where-the-code-is)

## Using it

### In the application

Open the **Split for printing** page of the side dock (the scissors, or `Ctrl+Shift+P`).

1. Pick your **printer** at the right of the toolbar, or type the size of its build volume ([more](PRINTING.md#choosing-the-printer)). The page says which one it splits for.
2. Choose the [**joints**](#joint-types) and their **clearance**, the gap left around each one. Choosing a printer sets it to 0.2 mm for filament and 0.1 mm for resin. If parts don't go together, raise it; if they are loose, lower it. It depends on your printer and material, so try a small model first.
3. **Split** acts on the selected models, or on every shown one if none is selected. It runs in the background: its card on the tasks page shows the progress and can cancel it, the bar under the buttons tells what it is busy with, and the 3D view shows [what it does](#watching-a-split).

The parts replace the model and become the selection. They are laid out on as many plates as needed, where the model was (or beside the other models if some are in the way), each turned the way it should be printed; tick **Keep parts assembled** to leave them where they are in the model instead. The page then tells how many parts, joints and plates there are, how much support they need, which types of joints were picked if that was automatic, which dowels or magnets they take, and warns about what deserves a look. Undo brings the model back in one step.

**Export parts...** writes each selected model to its own STL file. **Assembly guide...** writes [instructions](#the-assembly-guide) for every model that was split and whose parts are in the scene: undoing the split takes it away, redoing it brings it back. **Show assembly** plays the same [in the 3D view](#the-assembly-animation).

A model is cut along the axes of the scene, as it is placed there: turning it first changes where it can be cut. A model lying askew is straightened for the cuts when that saves parts.

### In a script

[Batch mode](../tests/README.md#batch-mode) does the same without a window:

```json
{
  "steps": [
    { "open": "statue.stl" },
    { "section": { "printer": "prusa-mk4s" } },
    { "export_parts": "parts" },
    { "assembly_guide": "guide.pdf" }
  ]
}
```

With [forces](#forces-and-strain), here a shelf bracket screwed to a wall, which holds 5 kg:

```json
{
  "steps": [
    { "open": "bracket.stl" },
    { "section": {
        "printer": "prusa-mini-plus",
        "joint": "auto",
        "forces": [{ "at": [180, 0, 90], "newtons": [0, 0, -50] }],
        "held": [[0, 0, 20], [0, 0, 80]]
    } }
  ]
}
```

`assembly_guide` covers every model split since the start, or since the last `clear`. `section` needs either `printer` or `volume`:

| Key | Value | Default |
| --- | --- | --- |
| `printer` | The id of a printer of the [catalog](#the-printer-catalog) | |
| `volume` | `[x, y, z]`, the build volume in mm | |
| `bed` | With `volume`: `"rectangular"` or `"round"` | `"rectangular"` |
| `target` | Index of the model, or `"all"` | `"all"` |
| `joint` | `"pegs"`, `"tenons"`, `"dovetails"`, `"dowels"`, `"magnets"`, `"auto"` for the best of them on each contact, or `"none"` for flat cuts to glue | `"pegs"` |
| `clearance` | Gap around joints, mm | 0.2, or 0.1 for a resin printer |
| `margin` | Kept clear along the edges of the bed and at the top, mm | 2 |
| `orient` | Whether to turn parts to need less support | `true` |
| `layout` | `"plates"` or `"assembled"` | `"plates"` |
| `forces` | A list of `{"at": [x, y, z], "newtons": [x, y, z]}`: what pushes or pulls the model, and where, in the scene | None |
| `held` | A list of `[x, y, z]`: points that can't move, in the scene. None: the model stands on its base | None |
| `weight` | Whether the model has to bear its own weight | `false` |

The `strain` step takes `target`, `forces`, `held` and `weight` too. All three steps take `walls`, `infill` and `infill_pattern`, as [`export_print`](PRINTING.md#in-a-script) does, for what the model is inside; without any of them, it is solid. It cuts nothing, and tells how much of what is safe the model has to bear, and where that is the most.

The `cut` step [cuts by hand](#cutting-by-hand), and `union` [makes one model of several](#uniting-models):

```json
{
  "steps": [
    { "open": "statue.stl" },
    { "open": "base.stl" },
    { "union": { "target": [0, 1] } },
    { "cut": { "plane": { "at": [0, 0, 120], "normal": [0, 0.2, 1] }, "joint": "tenons" } },
    { "export_parts": "parts" }
  ]
}
```

| Step | Key | Value |
| --- | --- | --- |
| `cut` | `plane` | `{"at": [x, y, z], "normal": [x, y, z]}`, in the scene: a point it goes through, and which way it faces, of any length |
| | `target`, `joint`, `clearance`, `forces`, `held`, `weight` | As for `section` |
| | `printer`, or `volume` and `bed` | Optional: to be told which parts are too large for it |
| `union` | `target` | A list of at least two models, or `"all"` (the default) |

## Cutting by hand

Under **Cut by hand** on the same page:

1. Tick **Show the cutting plane**. It appears in the 3D view, across the longest side of the selected models (or of every shown one if none is selected), in their middle.
2. Choose what it is **across**, its **position**, and how it is **tilted**, up to 60 degrees each way. Or drag its arrow in the view.
3. **Cut**. Every one of these models the plane goes through is cut in two; the others are left alone. The plane then hides, so that a second click can't cut the pegs off.

The joints, their clearance, the forces and the printer are those chosen above. The parts stay where they are, and become the selection: cut one of them again, or **Split** them all to have what is still too large cut, and everything laid out on plates. Undo brings the model back in one step.

- What falls apart on one side of the plane (the two legs of a statue) becomes separate parts.
- The cut is made where you say, even through a weak spot; no score is involved. Joints are still checked as [usual](#why-parts-are-not-weak), and you are told when there is no room for any, when they wouldn't hold the forces, and when a part is too large for the printer.
- A plane that only touches the surface, or would shave off less than 0.05 mm, cuts nothing: you are told.
- The guide covers all the cuts of a model, in an order that works, however it was cut. After cutting parts again, its first pages are about the last cuts, and the last ones about the first.

## Uniting models

Select two models or more, then **Unite** on the models page, or `Ctrl+J`. One model takes their place, with everything that is inside any of them (a *boolean union*): what overlaps is counted once, and the faces where two models touch are gone. The status bar tells how it went, and the result can be split like any other. Undo brings the models back.

- It is for a statue and its base, a handle and its tool, text on a plate: what is printed as one piece. It also cleans a model made of several solids pushed into one another.
- Models that don't touch become one model all the same, in several pieces; you are told.
- Forces and holds go to the new model.
- **Their surface must be closed**, but for holes too small to matter. Otherwise inside and outside mean nothing: it fails, names the model to repair, and changes nothing.
- To take a model out of another, or keep what they have in common: [Shaping and assembling by hand](EDITING.md#shaping).
- It is not how to undo a cut with joints. The gap left around each peg is really empty, and stays in the new model as a thin slit. Use undo; flat cuts (*None*) do close without a trace.

## Joint types

| Type | Good for | What to know |
| --- | --- | --- |
| **Pegs** | Most models | Round, two or more on each contact. Nothing else to print or buy |
| **Tenons** | Long, thin contacts: panels, legs, edges | Long keys that follow the material. They hold several times what the pegs that fit there would |
| **Dovetails** | Parts that must not be pulled apart, with or without glue | The part goes down a little aside, then slides until it stops. They need about twice the room of a tenon, so thin contacts may get none |
| **Dowels** | The strongest pins, and parts as large as the printer allows | A hole in each part, and a loose pin. Pins are printed with the parts, lying down, so their layers run along them; wooden or metal ones of the same diameter fit too (4, 5, 6, 8, 10 or 12 mm) |
| **Magnets** | Models to be taken apart again | A pair of disc magnets for each joint, to buy and glue in: 5×2, 6×2, 8×3, 10×3 or 12×3 mm. They hold far less than the others |
| **None** | Gluing flat faces | Nothing lines the parts up |
| **Automatic** | Not having to choose | Picks one of the first four for each contact, as below |

**Automatic** tries every type on each contact and works out how much of its strength each would use, for the [forces](#forces-and-strain) you gave or, without any, for twenty times the weight of what the joint carries: enough to handle the model and to knock it about a little. Then:

- If the parts are mostly pressed together or slid along each other, the simplest type that is strong enough wins: pegs, then tenons, then dowels.
- If they are mostly pulled apart, or bent so that one side opens, what grips best goes first: tenons, then dowels, then pegs. When most of a cut is pulled, dovetails replace them all, as they can't come out; all the joints of that cut then slide together.
- If none is strong enough, the strongest is kept, and you are told.

Magnets are never picked: they are to be bought, and hold the least. The page lists how many of each type were used.

Whatever the type, the material around each joint is checked the same way: see [Why parts are not weak](#why-parts-are-not-weak). Where a contact has no room for any, a warning says which parts have to be glued.

Printed dowels are laid out on the plates, as one more model for each plate that has some.

## Forces and strain

What a model has to bear decides which cuts and joints are good. In the **Forces** group of the page:

1. Choose a **direction** and a **strength** in newtons: 10 N is about the weight of 1 kg. *Push in* and *Pull out* follow the surface; the others follow the axes of the scene.
2. **Add forces**, then click on the model, once for each. A red arrow shows where it pushes, or from where it pulls.
3. **Add holds**, then click where the model is screwed, glued or clamped: a blue ball. Without any, it stands on its base: on all of it, even if it is not quite flat, as those of scanned models are.
4. Tick **Count its own weight** for a large model.
5. Set the **walls and infill** in the *Print* page as you will print: they count, and the colours follow when they change.
6. **Show strain** colours the model, from blue (hardly strained) through yellow to red (the most). The page tells how much of what is safe red is; above 100 %, the model is not safe there, whole or split. Where the strain is high, a place leans towards the colour of the most strained one around it, within a cube and a half of the simulation, so that a sharp inner corner, where models break, shows too.

Click *Add forces* again to go back to selecting models. Picking a force in the list lets you change its strength or remove it.

**Double click a force in the list to edit it:** a window asks for its direction and its strength. **Move…** applies them, then puts the force where you click next on its model; `Escape` leaves it where it is. What pushes into the surface, or pulls out of it, does so where it is moved as well. Once its model is turned, a force may go none of the ways there are: *As it is now* keeps its direction. A double click on a hold moves it the same way.

Forces belong to their model: they move and turn with it. They are not undo steps, but come back with a model that is.

**Splitting then takes them into account:**

- Cuts keep away from the most strained places, without making more parts for it.
- The load that goes through each contact is worked out, and its joints are made to hold **three times** that. When the usual ones can't, there are twice as many or more, or wider ones, up to four times the usual; *Automatic* also changes their type.
- The page tells how many times the load the weakest joint would hold, and names the parts to glue as well if it is less than three.
- If *Show strain* is ticked, the parts keep the colours of the assembled model: it is where the plastic itself has the most to bear, and where more walls or infill help the most.

**Once it is split, the parts bear their forces together**, and so do their joints:

- Forces and holds go on with the parts they are on. Add, change or remove them, and the strain of all the parts follows, as if they were assembled, wherever their plates are. The page also tells which joint is the most strained, and how much of what is safe that is.
- **Assembled view** shows the parts put together as the whole model, without playing anything. Click there to add forces and holds as on any model. With *Show strain*, each joint is drawn as a ball seen through the parts, in the colour of its own strain: from blue for none to red for all that is safe, or more. Click the button again to go back to the plates; changing the parts themselves does too.
- Splitting one of the parts again keeps its forces, on the parts it gives. Its new joints are made without them, since what goes through a part depends on the others, but their strain is worked out: look at it.
- If a part is removed or scaled, they no longer make the model: each is then taken on its own, standing on its base.

How it is worked out, and how far to trust it, is under [Strain and the strength of joints](#strain-and-the-strength-of-joints).

## The assembly guide

A PDF file, in the application's language, laid out like the leaflets of construction toys:

1. **A cover**: the model put together, one colour for each part, and how many parts, plates and steps there are.
2. **The plates to print**: a map of each, seen from above, with the number of each part. The numbers are those of the models and of the exported files. Not there if the parts were kept assembled.
3. **The parts**, with their number, size and plate, then the dowels and magnets needed: how many of each size.
4. **The steps**. Each shows what it takes, drawn apart with a line from each joint to its hole, the way to move it, and where all that is in the model. A bar at the bottom shows how far along you are. Small steps share a page.

The order always works. Cuts are nested, so undoing them from the last to the first only ever brings two sides together in one straight move, then a short slide for dovetails: no part has to be slipped in between two others (`assemblySteps()`).

The colours stay the same through the whole guide. When a step starts from what earlier ones made, it says which.

It is drawn on the processor, without the 3D viewer, so batch mode can write it on a machine without a display. The guide of the 28-million-triangle statue has 39 pages, takes 5 seconds and 10 MB; that of a simple model takes a fraction of a second and less than 1 MB. The file only uses fonts every PDF reader has, which write western European languages: other letters in a model's name show as `?`.

## The assembly animation

**Show assembly** has the parts of every split model go back together in the 3D view, with a bar below to go through it:

- **Play**, pause, the step before, the next one, the **speed** (a quarter of the usual one to four times as fast), and whether it starts again at the end.
- A **timeline** to drag back and forth, with a gap where each step is over. With the keyboard: the arrows for a second, Page Up and Page Down for a step, Home and End, and the space bar to play.
- The step in words: which parts go on which, whether to slide them then, whether to glue them.

With *Settings > Viewer > Animations* on *Low*, nothing moves: it opens paused on the first step, *next* and *previous* go straight from one to another, and *play* shows each in turn.

The parts have the colours and the numbers of the PDF guide, and the steps are its own. The view can be turned and zoomed while it plays. Closing the bar, undoing, or changing anything in the scene puts the parts back where they were: nothing was ever moved for real.

- At each step, parts that were not used yet leave where they lie and come over the others; dowels and magnets go in; the two sides close along the line they were cut apart on, then slide if their joints lock so. One movement starts before the last one ends, so it never stops on the way. In the end the model comes down in the middle of where its parts were.
- Parts that were kept assembled first move apart, all at once, and the model ends up where it is.
- It takes place over what still lies there, so that parts don't go through one another on their way, and the shadows under them follow.
- It lasts 90 seconds at most: with many steps, each goes faster.
- It needs the parts at the size they were cut. Once some are scaled, the button is off, and says why.

### How it moves

Nothing is recorded, and nothing follows from the picture before: `AssemblyMotion` (`assembly_motion.hpp`) works out where each part is **from the time alone**. That is what lets the timeline go backwards or jump anywhere, and the tests look at any moment of it: when a step is over, what it joined is exactly as it was in the model.

A part is placed by what it still has ahead of it. Every step where it is on the moving side adds a shift along the line that step closes on, from a gap wide enough to see between the two, down to none. What was joined before shares all later steps, so it moves as one. Before its first step, a part is on its way from where it lay, along an arc, turning the shortest way.

Parts start and stop gently: neither their speed nor their acceleration jumps (`eased()`). Each picture is drawn as soon as the screen has shown the one before, rather than on a timer, which would now and then miss one. The time between two pictures, as a program can measure it, varies more than what the screen really does; `FramePace` (`frame_pace.hpp`) evens it out, without ever drifting from the clock, so that parts advance as far in each picture.

Only places change while it plays, never meshes: each picture of the 28-million-triangle statue, in 45 parts, takes the application 3 ms, no more than a small model.

## Watching a split

While a model is split, a sheet of light sweeps it, looking for where to cut; the outline of each cut is drawn as soon as it is made, seen through the model; then the joints show. Once it is done, the parts glide from where they were in the model to their plates. Set *Settings > Viewer > Animations* to *Low* for none of it: for slower computers, or to save time.

What is shown is what happens, not a film of the right length: the threads that split tell a `Watcher` (`watcher.hpp`) each cut and each joint, where it is in the model, and the view picks up what came since its last picture. The result is the same to the last byte with a watcher or without. All of it is in layers of their own over the model, which is not drawn again for it, so it takes next to nothing from the split, even on models of millions of triangles.

## How it works

```
 model (triangles, as placed in the scene)
   |   repair: weld hairline cracks, close tiny holes, turn right side out
   |   straighten, if askew and that saves parts
   v
 Strain              with forces: what goes through the model, everywhere      strain.hpp, stress.hpp
   v
 planCuts            cut in two, again and again, until every part fits        planner.hpp, cut.hpp
   v
 JointType::design   joints wherever two parts touch, all cuts being known     contact.hpp, joint.hpp
   |   with forces: stronger ones until they hold                              strength.hpp
   v
 addLofts            sew plugs to one part, holes into the other               cut.hpp
   v
 bestOrientation     which way up each part needs the least support            orientation.hpp
   v
 arrangeOnPlates     which parts are printed together, and where               layout.hpp
```

`sectionMesh()` (`src/geometry/section/sectioning.hpp`) runs it all. With a plane chosen by hand (`SectionSettings::plane`), `cutAcross()` takes the place of `planCuts()`, and the model is turned for that plane to be level while it is cut; the rest is the same.

### Cutting

Every cut is a plane perpendicular to X, Y or Z. Cuts are nested: the first divides the model, the next ones each divide one of the parts. That guarantees the parts **can be assembled**, whatever their shape: undoing the cuts from the last to the first, everything under a cut meets everything over it in one straight move.

Triangles are cut directly, without a B-Rep or OpenCASCADE's boolean operations: these need the exact B-Rep of the mesh, which takes minutes and gigabytes to build for millions of triangles (see `Shape::toBRep()`), and a clean one. `split()` puts each vertex above or below the plane (on it counts as above), computes one point per edge between the two, and closes both halves with the outline those points draw. If the model is closed, so are the parts, wherever the plane goes; that holds by construction, not by tolerance.

What a cut makes fall apart (the two legs of a statue cut at the hip) becomes separate parts. Surfaces that overlap stay together: sculpted models often are several closed surfaces pushed into one another.

### Uniting

`unite()` (`unite.hpp`) is a true boolean union, in three steps:

1. **Find what meets.** A tree of boxes over the triangles of each solid (`triangle_tree.hpp`) gives the pairs of triangles that may cross.
2. **Decide**, for each corner, whether it is inside the other solid, and for each edge, which triangles it goes through.
3. **Keep** the triangles that are outside, drop those inside, and triangulate again the ones that are crossed, along the lines where they are.

What makes such an algorithm fail is rounding: two answers that contradict each other leave a hole. Here every question (is this corner over that edge, does this edge go through that triangle) is answered once, in one place (`triangle_pair.hpp`), and what follows from it about an edge or a triangle is deduced, never computed again. Rounding may move a point by next to nothing; the surface is closed in any case. Faces that touch exactly, which is what models put side by side have, are settled as if the first solid were larger by next to nothing. This is the method of [Smith and Dodgson](https://doi.org/10.1016/j.cad.2006.11.003), with the way the [Manifold](https://github.com/elalish/manifold) library settles ties; the code is our own.

Before, coordinates that differ by less than about a ten-millionth of the size of the whole are made equal: turning and moving models rounds them, and parts of a cut would otherwise miss each other by that much.

### Choosing where to cut

For a part that does not fit, up to 48 places along each axis, and those that divide it in equal lengths, get a **score**. The lowest wins. It adds up:

| Term | What it measures | Weight |
| --- | --- | --- |
| Extra parts | Parts it leads to, beyond the fewest possible | 1 each |
| No room | Share of the section where the material is too thin for a joint of the right size | 1.5 |
| Thin | Share of the section with a surface less than 3 mm over or under it: a slab or a flange that would break | 0.8 |
| Neck | How much smaller the section is than the part's average one: a wrist, a stem | 0.6 |
| Fragments | Parts smaller than 15 mm it makes | 0.5 each |
| Standing | How flat what it makes is, if that would only fit standing up, where it needs support that it doesn't lying down. 0 from half as thick as wide | 0.4 each |
| Unbalanced | How far it is from dividing the part in equal lengths | 0.15 |
| Pieces | Separate areas in the section, each to be aligned when assembling | 0.1 each, up to 0.5 |
| Strain | With forces: how much more its joints would have to bear, compared with the best place that leads to as few parts. 1 is about all they can take, and half of that only counts for a quarter: well under what joints hold, support and the rest matter more | 1, at most 1 |

So the number of parts comes first, except that one more is accepted to avoid a cut without room for joints. Strain never adds one: it is only compared between places that lead to as many parts, since getting away from it would take more cuts, each strained too. The last terms only decide between places that are otherwise alike. No cut comes closer than 10 mm to an end of a part.

The score is computed without cutting, from the triangles near the plane. What falls apart is only known after a cut, so up to six of the best places are cut for real, stopping as soon as the next one's score can't beat the best result.

On a part of more than 200,000 triangles, scores are computed on a coarser copy of it: its vertices are grouped by cells as wide as those of the grid sections are drawn on (0.5 mm or more), so what is lost would not have shown. The cuts themselves are always made on the real surface.

This follows *Chopper: Partitioning Models into 3D-Printable Parts* (Luo, Baran, Rusinkiewicz and Matusik, SIGGRAPH Asia 2012), with two simplifications: planes are perpendicular to the axes, and each cut is the best one at that point instead of keeping several partial solutions (a beam search). Both can be revisited in `planner.cpp` without touching the rest.

### Joints

Joints are designed once all the cuts are known, so no later cut can go through one. For each connected area where two parts touch (a `Contact`), the joint type decides how many joints, how large and where. A **clearance map** tells it how much solid material surrounds each point of the area, over the depth the joint needs: outer walls, cavities hidden under the surface, other cuts and joints already placed all count. The map is made of cells, 0.25 mm wide or more on very large contacts, and always rounds to the safe side.

**Pegs** (`joints/peg_joint.cpp`):

- As wide as the contact calls for: a fifth of the square root of its area, from 3 to 12 mm. They are 1.25 times as long as wide, and at least 4 mm.
- At least two, as far apart as the material allows, so parts can't turn around one; more on a large contact, to cover 3 % of it, up to nine. If two of the right size don't fit, smaller ones are tried. If only one fits, it is square with rounded corners, which can't turn either.
- The foot is widened by a small cone, since a sharp corner there is where printed pegs snap. The hole widens the same way.
- The tip is chamfered to find its hole. The hole ends in the same chamfer, 0.5 mm further, which leaves room for glue.
- They stand on the lower part, or on the upper one where it has clearly more material to hold them.

The other types share their rules: the sizes to try, walls all around, two or more joints far apart, a chamfered tip, a hole a little deeper.

- **Tenons** (`tenon_joint.cpp`) are two and a half times as long as wide, and turned the way the material runs, among 12 directions. One is enough to keep parts from turning; up to six cover a tenth of the contact.
- **Dovetails** (`dovetail_joint.cpp`) are tongues whose sides lean out by 24 degrees, which prints without support. The slot starts with a pocket wide enough for the end of the tongue, and gets slightly tighter along the slide. All of it stays within the contact, so nothing shows from outside. The parts across a cut move together, so all its dovetails have the same size and direction: both are chosen for the whole cut (`designTogether()`).
- **Dowels** (`dowel_joint.cpp`) go as deep in both parts. A pin has a flat along its length, to be printed on. Where only one fits, it is square.
- **Magnets** (`magnet_joint.cpp`): the one below stands a little proud and enters the pocket above, so the parts can't slip sideways.

Joints are sewn to the cut faces: the face is triangulated again around the foot of the peg, and its walls are joined to it. No boolean operation here either, so a closed part stays closed. Where a part is several solids pushed into one another, the hole goes through each of them.

### Strain and the strength of joints

With forces, `Strain` (`strain.hpp`) finds what goes through the model before it is cut:

- The model is laid over a grid of about 160,000 cubes (`voxels.hpp`), which bend like the plastic they stand for (`stress.hpp`): the finite element method, with the simplest elements that bend right (eight corners, and the incompatible modes of Wilson and Taylor; `cube_element.hpp`). Elements with 27 nodes were tried too: no better for the same time, and much harder to solve where a surface cuts them.
- **Cubes the surface goes through only count for what is inside.** Each is looked at in 27 parts, and in eighths of those the surface goes through, put on the side where there is more around; its stiffness is that of what is full (the *finite cell method*). Filling whole cubes would turn a slope into stairs, whose steps look up to several times more strained than the slope is.
- **Walls are solid, and what is inside them is not.** Each of these 27 parts counts for what of it is within the walls, or within 0.8 mm of the top or the bottom, as the model stands. The rest is as stiff, and as heavy, as the infill is on the whole, **upright on one hand and sideways on the other**: a grid is four times stiffer upright. How hard its lines work follows from the energy the infill stores as a whole: soft infill stretches a lot and bears little. Where lines cross or bend, they bear more than that.
- How stiff infill is comes from its geometry (`infill_stiffness.hpp`). A piece of each pattern that repeats was cut into up to 700,000 small blocks, at 10, 20, 40 and 70 % full, and stretched every way by finite elements. Five numbers are kept of what comes out, for a material that gives the same way all around the vertical. Since nothing says how a pattern is turned compared with the forces, they are halfway between those of a pattern strained alike all around and of one loaded alike (Hill's mean). Checks that have an exact answer came out right: a grid pulled along its lines is half as stiff as it is full, and any pattern of upright walls, pulled upright, as stiff as it is full.
- Loads and holds press on the material itself rather than on the corners of the grid, and a hold gives by next to nothing. Without holds, the model stands on everything that has nothing under it and ends within 0.5 % of its height from its lowest point. Holding the lowest layer of cubes only, as it used to, made a statue stand on one corner of its base, which looked more strained than its ankles.
- The strain at a point is a smooth surface put through what the cubes around it bear, the closer the more (the *patch recovery* of Zienkiewicz and Zhu), and the worst is only looked for inside the material.
- The whole is solved by conjugate gradients, each step starting from what coarser and coarser grids tell (`multigrid.hpp`): 10 to 100 steps instead of hundreds. It usually takes one to seven seconds on 16 threads, whatever the number of triangles. The statue measured under [Speed](#speed) takes 4.4 s there, 11 s on 4 threads and 39 s on one.
- The strain shown is von Mises' stress over what is allowed: what holds one printed layer to the next, 17 MPa, divided by 3. Parts can be printed any way up, so any stress may pull layers apart; that is on the safe side.
- Right where a force or a hold is, the stress depends on how it is applied, which is not known: within an eighth of the size of a compact model or so, these places take the colour of their surroundings, and are left out of the worst strain. Give screws a washer, and room.

Then, for each contact (`strength.hpp`):

- **The load** on it is the sum of what the cubes on one side do to those on the other: a pull, a push sideways, a bend and a twist. Forces balance on every part, to the thousandth (`section_strength_test.cpp`).
- **The joints share it** like the bolts of a joint in mechanics: the sideways push evenly, the twist by their distance to the middle, the pull and the bend as when the parts lean on each other at the edge that is pressed. Friction, glue and the faces pressing on each other are not counted.
- **What each holds** is its section times 17 MPa, as its layers may lie across it, and 50 MPa for dowels, printed lying down. What is further in than the walls is infill, and only counts for as much as it is stiff: a peg 8 mm wide, with three walls and 20 % of lines, holds 58 % of what a solid one would. Magnets hold what their maker says, which is far less.
- If two parts touch in several places, all of their joints are taken together. Where they only touch on a sliver with no room for a joint, and hardly press or pull on each other there, the joints around hold them: nothing is said about it.
- As long as they hold less than three times the load, joints are designed again with 2, then 4 times the usual section (`JointSettings::reinforcement`).

**Once split**, the same is worked out again whenever the forces change (`joint_strain.hpp`, `assemblyStrainTask()`): the model as it was before the cuts is simulated, each cube goes to the part that fills it the most, and what goes from part to part is shared by the joints each cut has. Cubes that no part fills, in the gap around a peg or the hole of a magnet, go to the part next to them: otherwise what goes through them would be lost. A joint at 100 % bears a third of what breaks it, as the plastic does. `section_joint_strain_test.cpp` checks that:

- it gives what the split itself found, for each type of joint, to 1 %;
- all of a force at the end of an arm goes through each of its cuts, to 1 %, and bends each joint as the formulas say, to 2 %: the closer to what holds the arm, the more;
- three times the force is three times the strain, and parts pressed together hardly strain their joints.

**How accurate it is**, against the formulas of mechanics books, at the usual 160,000 cubes. `section_stress_test.cpp` checks most of these:

| | Off by |
| --- | --- |
| How far bars and tubes bend, straight or askew on the grid, down to walls of 1 mm | 1 to 2.5 % too little |
| Strain halfway along them | up to 3 % too low |
| On the sides of a square bar that is twisted | up to 1 % |
| Strain in the arm of a bracket, and in what it hangs from | up to 2 % |
| Beside a round hole | 3 to 8 % too low |
| A wall 3 mm thick and 30 mm wide: strain, and how far it bends | 1 to 4 % too low |
| Walls three to four cubes thick | 2 to 9 % too low |
| The highest strain near where a bar or a tube is held | 4 to 10 % under the formula |

The last one is not an error of the grid: a million cubes give the same for thick bars. Where a bar is clamped it can't get narrower, which eases the plastic, and the formula leaves that out.

In a sharp inner corner, there is no right value to compare with: in theory the strain there has no limit, and it goes up with a finer grid. Real corners are always a little round. Take the number there as a warning, and round the corner.

**How far to trust it.** It is an estimate, for deciding where to cut and which joints to use, not a proof that something is safe:

- Everything is in PLA, at room temperature. The numbers are those of [Prusament PLA's data sheet](https://www.matterhackers.com/r/xFvGl8): 51 MPa along the lines, 17 MPa between layers, a stiffness of 2.3 GPa. Another plastic changes them; bond between layers is what varies most from one printer to the next ([a review](https://pmc.ncbi.nlm.nih.gov/articles/PMC6414919)).
- **Infill is an estimate.** Upright and sideways are told apart, but not one side from another: along its lines, a grid holds better than across. Thin lines that buckle or come off the walls are not worked out. With under 20 % of infill, or concentric lines, take the numbers with more care still.
- Walls and infill are those of the model printed in one piece, as it stands. Parts have walls of their own where they are cut, which makes them stronger, and may be printed another way up.
- Joints are taken to have the walls and infill of the *Print* page, as if they were round.
- Loads are steady: no shocks, no vibrations, no years of load, under which PLA creeps.
- Some models are too thin everywhere, or stand on too little, such as a flower on the tip of a petal. When no balance is found, or the model would move by more than a tenth of its size before it breaks, you are told not to rely on the numbers.
- Walls thinner than about two cubes are not reliable. A cube is about a fiftieth of the size of a compact model.
- It was compared with formulas, not with parts printed and broken.
- The cuts are not in the simulation: parts are taken to hold together as firmly as the model did, which is what the joints are made for. Real joints have some play and give a little, so a model held in several places may share its load otherwise between them.

Never rely on it for anything that could hurt someone if it broke.

### Orientation

For each part, up to 122 directions are tried: its six sides, its 16 largest flat faces (cut faces are often the best to lie on), and 100 spread all around. A quick estimate ranks them, as if supports went down to the bed through anything (`direction_scan.hpp`; it is what a [graphics card](#graphics-cards) can do); the best eight that fit the printer are measured on a grid, column by column: the space between each surface leaning out by more than 45 degrees and what is under it, bed or part. The lowest total wins:

| Cost | In mm³ of support |
| --- | --- |
| Support | 1 per mm³ |
| Surface resting on support, which it marks | 2 per mm², twice that where the support also stands on the part |
| Too little contact with the bed (under 5 % of the footprint) | 0.5 per missing mm² and mm of height |
| Pegs standing up, whose layers are their weak direction | 5 per mm² of section |
| Height | 1 per mm |

Holes are left out: they are narrow enough to print without support. The part is then turned around the vertical to take the least room on the bed, or to fit across it.

### Plates

Parts are spread over plates in rows, 5 mm apart, the deepest first. On a round bed, rows only use the square inscribed in it; a part too large for that square gets a plate of its own. A plate stands for one print; it is not a tight nesting, which slicers do well.

### In the background

`application::tasks::sectionTask()` wraps all this in a `Task` for the `TaskManager`, like an import or an export:

- `prepare()`, on the UI thread, takes a handle to the model's mesh and its placement. Nothing is copied.
- `work()`, on the `Dispatcher`'s pool, runs `sectionMesh()`. The geometry layer depends on no other, so it is given what it needs by a `Monitor`: a `parallelFor`, a progress callback, whether the task was cancelled, which it checks between steps, a `Watcher` to [show what it does](#watching-a-split), and an `Accelerator` if there is a graphics card. The result does not depend on the number of threads, nor on the card. See [Speed](#speed).
- `apply()`, back on the UI thread, adds the parts to the scene and removes the model, as one change of the view. If the split fails or is cancelled, the scene is untouched.

The task writes the model, so edits made to it meanwhile wait for the end of the split.

## Why parts are not weak

| Weakness | What prevents it |
| --- | --- |
| A cut through a narrow place | *Neck* and *no room* in the score |
| A thin slab or flange left by a cut just beside a surface | *Thin* in the score, and the 10 mm kept from the ends |
| Crumbs | *Fragments* in the score |
| A hole that comes out of the part, or leaves a paper-thin wall | The clearance map: at least 1.6 mm (four lines of a 0.4 mm nozzle), or 30 % of the peg's diameter, all around and behind the hole |
| Two holes meeting inside a part | Joints already placed count as walls |
| A dovetail that breaks its slot as it slides | The walls are checked around the whole slot, pocket included |
| A cut through a joint | Joints are designed after the cuts |
| A peg that snaps | Its proportions, the cone at its foot, as much material under it as its radius, and the cost of printing it standing up |
| A contact held by too little | Pegs and dowels aim at 3 % of it, magnets at 5 %, tenons and dovetails at 10 %. If two parts only touch where the material is too thin for any, and are not held together through other parts either, a warning names them: they have to be glued |

What this can't do is make a fragile model strong: a 2 mm antenna stays a 2 mm antenna. Without [forces](#forces-and-strain), these are rules of thumb on the geometry; with them, joints are also checked against the load each has to bear.

The user is warned when the surface of the model has holes, when nothing but glue would hold two parts, and when a part is smaller than 15 mm. With forces, also when the joints between two parts would hold less than three times the load, when the model itself would not be safe in one piece, and when some of it is not attached to what holds it.

## Adding a joint type

`JointType` (`src/geometry/section/joint.hpp`) is all the rest of the code knows about joints. Finding contacts, measuring the material, sewing shapes, keeping joints apart, warning about weak contacts, the list in the application and the batch step need no change.

Say you want square keys:

1. Write the class, in `src/geometry/section/joints/square_key.hpp` and `.cpp`:

   ```cpp
   std::string_view SquareKey::id() const noexcept
   {
       return "square-key";
   }

   // How far a key may stick out: parts are cut that much shorter.
   double SquareKey::reach(const JointSettings& /*settings*/) const
   {
       return 5.0;
   }

   // The solid material a key of that size needs: across the cut, in the part that carries it, in the other.
   JointRoom SquareKey::room(double /*size*/, const JointSettings& settings) const
   {
       return {.radius = 2.0 * std::numbers::sqrt2 + 2.0 * settings.clearance + settings.minWall, .depthRoot = 3.0, .depthOther = 8.0};
   }

   // The keys of one contact: here, one, where the material is the thickest.
   std::vector<Joint> SquareKey::design(const Contact& contact, const JointSettings& settings) const
   {
       const auto needed = room(4.0, settings);
       const auto best   = contact.clearance(needed.depthRoot, needed.depthOther).best();
       if (best.distance < needed.radius)
           return {}; // no room: the user is told if the contact ends up without any joint

       const double wide = 2.0 + settings.clearance;
       Joint        joint;
       joint.position = best.position;
       joint.size     = 4.0;
       joint.length   = 5.0;
       joint.strength = 16.0; // mm2 that must break
       joint.room     = needed;
       // Each solid is a stack of outlines with the same number of points, from the cut (height 0) up.
       joint.plug   = {{roundedSquare(best.position, 2.0, 0.1), 0.0}, {roundedSquare(best.position, 2.0, 0.1), 5.0}};
       joint.socket = {{roundedSquare(best.position, wide, 0.1), 0.0}, {roundedSquare(best.position, wide, 0.1), 5.5}};
       return {joint};
   }
   ```

2. List it in `jointTypes()` (`joint.cpp`). The first one is the default. For *Automatic* to pick it too, give it to `AutomaticJoint` there.
3. Name it for the user: `section.joint_type.square-key` in every `assets/locale/*.json`.
4. Test it. `sectioning_test.cpp` has this very class (*any joint type can be used*) and `checkedSection()`, which checks what must hold for any type: closed parts that fit the printer and add up to the model.

With forces, joints that don't hold are designed again with a larger `JointSettings::reinforcement`: how many times the usual section to aim at. `mostWith()` (`joints/arrange.hpp`) tells how many joints that allows. A type that ignores it, like this one, still works: a warning then tells when it is too weak. `Joint::strength` is all the calculation needs to know, and `Joint::type` is filled in for you.

### Joints that slide, loose pieces

Most types only need the four methods above. Two more things a joint can do:

- **Slide.** Set `Joint::slide` to how far, and which way, the part above moves along the cut once it is down. The parts across a cut move as one, so all its joints must slide alike: override `designTogether()`, which gets every contact of the cut, as dovetails do. The guide then draws both moves.
- **Take a loose piece.** Give both parts a hole: a `plug` whose heights are negative goes into the part it stands on. Set `Joint::loose` to the piece, a dowel or a magnet. It is counted, laid out if it is printed, and shown in the guide. For another kind, add it to `LoosePiece::Kind`, `meshOf()` and the texts of `guide.*` and `section.pieces.*`.

`section_joint_test.cpp` checks the walls around the joints of **every** type listed, and that nothing is in the way of putting the parts together, on contacts of many shapes. A new type is covered as soon as it is in `jointTypes()`.

A joint that changes the outline of the cut itself, such as a dovetail running out through the side of the model, would need cuts that are not flat. That is a change to `Planner::make()`, not to joints.

## The printer catalog

`assets/printers/catalog.json` lists the printers with their build volume. To add one, add a line to `printers`:

```json
{"id": "prusa-mk4s", "manufacturer": "Prusa", "name": "MK4S", "technology": "fdm", "bed": "rectangular", "width": 250, "depth": 210, "height": 220, "source": "https://www.prusa3d.com/product/original-prusa-mk4s-3d-printer/"}
```

| Key | Meaning |
| --- | --- |
| `id` | Unique, in lowercase letters, digits and dashes. Never change it: scripts and settings refer to it |
| `manufacturer`, `name` | As shown; the list is sorted by both |
| `technology` | `"fdm"` (filament) or `"resin"`: sets the default clearance |
| `bed` | `"rectangular"`, or `"round"` for delta printers |
| `width`, `depth`, `height` | **Build volume** in mm, along X, Y and Z: what the printer can print, not the size of its plate. For a round bed, `width` and `depth` are its diameter |
| `source` | The page the numbers come from, the manufacturer's if possible |

`PrinterCatalog` (`src/application/service/printer_catalog.hpp`) reads it at startup and refuses entries that make no sense, naming the printer. `printer_catalog_test.cpp` checks the file itself. If it can't be read, the application works without it, with custom sizes only.

## Speed

On a 16-core Ryzen 9 7945HX with a GeForce RTX 5070, optimised build, medians of three runs. **Lucy**, the 28-million-triangle statue of `scripts/fetch-assets.py`:

| Split for | Parts | Time |
| --- | --- | --- |
| Prusa MK4S | 38 | 8.6 s |
| The same, without turning the parts | 38 | 7.4 s |
| Prusa Pro HT90 (round bed) | 28 | 9.6 s |
| Prusa MINI+ (small) | 89 | 11.2 s |
| Prusa MK4S, automatic joints made for two forces | 38 | 15.1 s |

Opening the file takes 1.2 s, working out its strain alone and colouring it 6.2 s, exporting the parts 1.1 s, and the assembly guide 5 s. Cutting it once by hand, with joints, takes 3 s, and uniting it with a copy of itself a little aside, 56 million triangles in all, 6.7 s.

Each step on its own, for a ball 500 mm wide of 2 million triangles, in ms:

| Step | 1 thread | 4 | 16 | 32 |
| --- | --- | --- | --- | --- |
| All the cuts | 6203 | 1777 | 767 | 608 |
| Scan in 122 directions, processor | 558 | 147 | 51 | 47 |
| One part's way up | 267 | 109 | 100 | 94 |
| Where parts touch | 90 | 26 | 13 | 13 |
| One cut | 41 | 21 | 18 | 15 |
| Repair | 26 | 7 | 3 | 4 |
| **Everything** | **9669** | **2687** | **1099** | **962** |

The scan takes 11 ms on the graphics card, which brings everything down to 898 ms.

What makes it scale, from the largest pieces of work to the smallest:

- **Parts are cut in rounds.** Parts have nothing to do with each other once cut apart, so all those still too large are cut at the same time, then all those that made, and so on. They are numbered afterwards, as if they had been cut one after the other.
- **Joints are designed in waves.** Cuts that share no part get their joints at the same time; the others wait for one another, since joints already placed count as walls.
- **Every pass over a surface is split in blocks**: cutting, finding what falls apart, listing the triangles near each candidate, scanning directions.
- **All of these loops share the operation's threads** (`platform::threading::LoopTeam`). Loops are nested, and parts are of very different sizes: with a fixed share of the threads for each, most would wait for the largest part. Here, a thread with nothing left to do helps with any loop still open.

Millions of triangles don't fit in a processor's cache, so past about 16 cores it is the memory that limits planning, not the number of threads.

To measure it again, on whole models or step by step, see [`benchmarks/`](../benchmarks/README.md#sectioning).

## Graphics cards

Ranking 122 directions means 122 passes over the whole surface of each part: the one step that is nothing but arithmetic. It runs on the graphics card if there is one, through OpenCL, or Metal on Macs with Apple's processors: nothing to build Splinter3D with, `platform/gpu/` looks for the system's library when it runs. Without one, or if anything goes wrong, the processor does it.

- **The parts are the same**, to the last bit, whatever did the work: both do the same operations on 32-bit floats, in the same order, and add up whole numbers, whose order does not matter. Before a device is used, it has to find exactly what the processor does on a trial; `section_accelerator_test.cpp` checks more cases on every device of the machine it runs on.
- **A device is only given what it is faster at.** The first time a model of 200,000 triangles or more is split, each device is timed against the processor (`SectionAccelerator::prepare()`, in the background: the split doesn't wait for it). It then takes a part if it should be done before a quarter of the processor's threads would be.
- **Expect a few percent.** On the statue above, the card saves 4 to 10 % of the split: the rest of the work is not arithmetic. The integrated Radeon, which would have to share memory with 16 cores, saves nothing.
- **Integrated graphics are used on machines without a graphics card.** They share the memory of the processor, so next to a card they would slow down the rest more than they help.

| Graphics | Goes through | Tried |
| --- | --- | --- |
| NVIDIA, Windows | OpenCL, in the normal driver | GeForce RTX 5070 |
| AMD, Windows: cards and integrated | OpenCL, in the normal driver | Radeon 610M (integrated) |
| Intel, Windows | OpenCL, in the normal driver | No |
| Linux | OpenCL. NVIDIA: its driver. AMD: ROCm's OpenCL, or Mesa's rusticl once enabled. Intel: its compute runtime | No |
| Apple Silicon | Metal, in macOS. Counts as integrated graphics | No: see below |
| Macs with Intel processors | OpenCL, in macOS, which has deprecated it | No |

What was not tried uses the same code, and is only used if it passes the trial above.

**One program for both.** The scan is written once, in what OpenCL C and Metal's language have in common; `platform/gpu/device.hpp` lists the few words that differ. So the cards tried here run the same arithmetic as a Mac would.

**Metal was written without a Mac.** Its calls were checked against a stand-in that enforces the rules of Apple's documentation, and its program was run as C++ on the processor, with the same results. Apple's own compiler has not seen it. On a Mac, before relying on it:

1. Build with `--tests`. `gpu_device_test.cpp` and `section_accelerator_test.cpp` run on every device found; they say *skipped* if none is.
2. Run a [benchmark](../benchmarks/README.md) with `--gpu off --gpu apple`, to see what it brings.

If the program does not compile there, or rounds differently, the application says so in its log and the processor does the work: the parts are right either way.

*Settings > Splitting* turns it off. To compare devices, set `SPLINTER3D_GPU` to `off`, or to part of a device's name (`rtx`, `radeon`, `apple`), which then does everything it can.

The other steps stay on the processor. Cutting and planning are mostly spent moving through memory, and measuring the best eight directions needs a grid sorted column by column: both could move to the card later, behind the same `Accelerator`.

## Limits

- Cuts are flat, and perpendicular to the axes unless [made by hand](#cutting-by-hand). Dovetails are inside the cut face; they don't run out through the surface of the model.
- Supports are estimated by geometry alone, for one overhang angle (45 degrees). Your slicer decides in the end; the volume shown is the space supports fill, not the plastic they take.
- A model whose surface has holes is cut anyway, gaps being closed with straight lines. Look at the parts in your slicer, or repair the model first. Holes too small to matter are filled first: the statue above has 27, all under 1 mm, and its 38 parts have none.
- At most 500 parts: beyond, the unit or the printer is probably wrong.
- The parts of a model made of several solids pushed into one another overlap inside, as the model did. Slicers print them as one; volumes count the overlap twice. [Uniting](#uniting-models) it with something first avoids that.
- Uniting needs closed surfaces, and so do [subtracting and intersecting](EDITING.md#shaping).

## Where the code is

| File | Role |
| --- | --- |
| `src/geometry/section/sectioning.hpp` | `sectionMesh()`: the whole process, its settings and its result |
| `src/geometry/section/planner.hpp` | Where to cut |
| `src/geometry/section/cut.hpp` | Cutting a mesh in two, sewing solids to a cut face |
| `src/geometry/section/unite.hpp`, `triangle_tree.hpp`, `triangle_pair.hpp`, `forest.hpp` | Uniting solids: the method, which triangles may cross, whether they do, what hangs together |
| `src/geometry/section/contact.hpp`, `raster.hpp` | Where parts touch, and how much material is around |
| `src/geometry/section/joint.hpp`, `joints/` | What a joint is; each type, the automatic choice, and what they share (`arrange.hpp`) |
| `src/geometry/section/loads.hpp`, `strain.hpp`, `stress.hpp`, `cube_element.hpp`, `voxels.hpp`, `cube_grid.hpp`, `multigrid.hpp` | What the model bears and is made of; how strained that makes it; the simulation, one of its cubes, what the model fills of them, their numbers, and the coarser grids that solve it quickly |
| `src/geometry/section/strength.hpp` | What joints hold, and tougher ones where they have to be |
| `src/geometry/section/joint_strain.hpp` | How strained each joint is, once the parts are assembled |
| `src/geometry/section/assembly.hpp` | In which order the parts go back together |
| `src/geometry/section/orientation.hpp`, `layout.hpp` | Which way up, on which plate |
| `src/geometry/section/direction_scan.hpp` | The quick estimate of every way up, and `Accelerator`, what may do it instead of the processor |
| `src/geometry/section/build_volume.hpp` | What fits a printer |
| `src/geometry/section/watcher.hpp` | Who is told of each cut and joint as it is made |
| `src/geometry/section/mesh.hpp`, `polygon.hpp`, `math.hpp`, `placement.hpp`, `monitor.hpp`, `parallel.hpp`, `numbered.hpp`, `error.hpp` | The mesh it works on, triangulation, vectors, placements, progress and cancellation, loops, runs of numbers, failures |
| `src/application/tasks/section_tasks.hpp`, `strain_tasks.hpp` | `sectionTask()` and `exportPartsTask()`; `strainTask()` and `assemblyStrainTask()` |
| `src/application/tasks/union_tasks.hpp`, `split_history.hpp` | `unionTask()`; which splits the guide is about, whatever is undone or cut again |
| `src/application/service/cut_placement.hpp` | Where the cutting plane is, as it is set on the page and drawn |
| `src/application/service/model_loads.hpp` | The forces put on models, and their arrows |
| `src/application/service/printer_catalog.hpp` | The printers |
| `src/application/service/section_accelerator.hpp` | The scan on graphics cards |
| `src/application/service/assembly_guide.hpp`, `src/application/tasks/guide_tasks.hpp` | The guide's pages, and the task that writes them |
| `src/application/service/assembly_motion.hpp`, `assembly_show.hpp` | The assembly animation: where everything is at any time; several models on one timeline |
| `src/application/service/split_progress.hpp` | What a split did so far, for the view |
| `src/application/service/part_colours.hpp` | The colours of the parts, in the guide and the animation |
| `src/rendering/renderer/illustrator.hpp`, `src/rendering/document/pdf.hpp` | Drawing parts without a display; writing PDF files |
| `src/platform/gpu/`, `src/platform/threading/loop_team.hpp` | OpenCL and Metal devices; threads shared by nested loops |
| `src/application/workflow/batch_runner.hpp` | The `section`, `cut`, `union`, `strain`, `export_parts` and `assembly_guide` steps |
| `src/ui/panels/section_panel/` | The page of the side dock, and the window that edits a force |
| `src/ui/framework/occt/model_viewer_panel.hpp`, `mesh_presentation.hpp` | Placing forces with clicks, drawing models in the colours of their strain, and the cutting plane |
| `src/ui/framework/occt/split_overlay.hpp`, `assembly_player.hpp`, `frame_pace.hpp` | Drawing the cuts as they are made; drawing the assembly animation, and how far it goes in each picture |
| `src/ui/panels/assembly_bar/`, `src/ui/widgets/timeline/`, `src/ui/widgets/stage_bar/` | The bar under the view, its timeline, and the bar that tells how far a split is |

Tests: `tests/unit/geometry/section*_test.cpp`, `tests/unit/application/section_tasks_test.cpp`, `union_tasks_test.cpp`, `cut_placement_test.cpp`, `model_loads_test.cpp`, `section_accelerator_test.cpp`, `assembly_guide_test.cpp`, `assembly_motion_test.cpp`, `split_progress_test.cpp` and `printer_catalog_test.cpp`, `tests/unit/rendering/`, `tests/unit/platform/gpu_device_test.cpp` and `loop_team_test.cpp`, `tests/integration/ui/section_panel_test.cpp`, `split_animation_test.cpp`, `assembly_animation_test.cpp`, `frame_pace_test.cpp`, `mesh_presentation_test.cpp` and `model_viewer_panel_test.cpp`, and `Sectioning` and `CuttingAndUniting` in `tests/end_to_end/test_batch_mode.py`.
