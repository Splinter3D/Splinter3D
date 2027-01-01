# The workshop

Models are shown in a maker's workshop, at their real size: a 30 mm figurine on the plate of a printer, a 2 m statue in the middle of the room. A plain background can't tell one from the other.

- [Using it](#using-it)
- [What models stand on](#what-models-stand-on)
- [How it is made](#how-it-is-made)
- [Keeping it fast](#keeping-it-fast)
- [Changing it](#changing-it)
- [Limits](#limits)
- [Where the code is](#where-the-code-is)

## Using it

It is on by default. The **Workshop** button of the toolbar turns it off and on, as does *Settings > Viewer > Show models in a workshop*. Without it, models are on the plain background, seen without perspective, as before.

The dark theme has the room in the evening, lit by its lamps; the light one by day, with the sun through the windows.

Nothing of it is a model: clicks go through it, it is in no export, and the view is framed on the models only. The models don't move either: the room is put around them. What would stand between the eye and the models, such as a wall the camera went behind, is not drawn.

## What models stand on

The smallest of these that holds every shown model, as they lie in the scene, all together:

| | Up to (width, depth, height) |
| --- | --- |
| **The plate of your printer**, on the desk | Its build volume, for the [printer](PRINTING.md#choosing-the-printer) picked in the toolbar. A plate larger than 700 x 620 mm is left out: the desk couldn't hold it |
| **The desk** | 1040 x 660 x 900 mm |
| **A pedestal**, as large as the models need, and lower the taller they are | 1200 x 1200 x 1800 mm |
| **The floor**, in the middle of a room that grows with them | Anything |

Everything around has its real size too: the mug is 95 mm high, the ruler has its millimeters, the grid of the plate its centimeters, the holes of the pegboard are an inch apart, the door is a door.

While a model is dragged, the room stays as it is; it follows once the button is let go.

## How it is made

There is no file: no model, no picture, nothing to download, nothing to keep up to date. The room is built by code, in real dimensions, when it is first needed:

```
 WorkshopPlan        what to stand on, how large, day or evening          application/service/workshop.hpp
   v
 buildWorkshop       walls, windows, furniture: boxes, tubes, turned      rendering/scene/workshop.hpp,
   |                 shapes, each of a colour and a finish                furniture.hpp, scene_mesh.hpp
   v
 bake                the light that reaches each corner of it all         rendering/lights/baking.hpp
   v
 WorkshopScene       on the graphics card, and around the models          ui/framework/occt/workshop_scene.hpp
   v
 the shader          what surfaces look like close up                     ui/framework/occt/workshop_shader.hpp
```

**The light** is worked out once, on the processor, and kept in the corners of the meshes. Each gets what comes straight from the windows, the lamps and the sky, by looking at points all over them and at what stands in between; then what the walls, the floor and the furniture send back, by looking in 48 directions around. So there are soft shadows, dark corners, and the white wall is a little warm next to the wooden desk. Furniture is taken as the boxes and cylinders it is made of: a ray against those costs far less than against triangles.

**The shader** adds what is too fine for the corners: the grain and planks of wood, concrete and its joints, the marks of the ruler, filament on its spools, all computed from where a point is; what shines in what is glossy, lamps and windows being known by their shape; and the edge of the sun on the floor, sharp at any distance.

**The shadow under the models** is the only light that changes with them (`rendering/lights/contact_shadow.hpp`). It comes from their footprint, a small map of how high each spot of a model is over the ground: dark and sharp where it touches, lighter and wider above. The footprint is worked out in the background, once for each mesh and rotation; moving a model only moves it.

## Keeping it fast

Nothing about light is worked out while drawing, so the room costs about the same as any mesh of its size: 96 000 triangles, in one pass, with one program, no shadow map, no picture to load, no second pass.

| | Graphics card time per picture | |
| --- | --- | --- |
| With the workshop | 0.30 ms | GeForce RTX 5070, 1448 x 846, smooth edges, a small model |
| Without | 0.09 ms | |

The room takes a quarter of a second to build on 32 threads, and about 3 s on one, in the background: models can be worked on meanwhile.

On a slower computer, the view adapts (`ui/framework/occt/drawing_quality.hpp`). When drawing stays slower than 45 ms a picture, it gives up smooth edges, then draws at three quarters of the resolution, then at half; each step is only kept if it saves at least 15 %. A model of 28 million triangles, slow because of itself, doesn't make everything blurred for nothing.

If it is still too slow, turn the workshop off: that is what the button is for.

## Changing it

**Add a piece of furniture**: a function in `furniture.cpp` that adds shapes to a `Builder`, in millimeters, around the point it stands on, its front towards -Y; then a line in `workshop.cpp` that puts it in the room. Its light and shadows come by themselves.

**Add a finish**: a value of `Finish`, and what it looks like in `workshop_shader.cpp`. The shader is in the GLSL every computer with OpenGL 2.1 understands, which has no integer arithmetic and no arrays of constants.

**Change what models stand on**: `workshopFor()` in `application/service/workshop.cpp`.

To look at the light alone, work on `bake()` with its unit tests (`tests/unit/rendering/workshop_test.cpp`): a room with one lamp, one wall in the way.

## Limits

- **Speed was measured on one fast graphics card only.** What is above is meant for modest hardware, and the lower levels were tested by pretending pictures are slow; how it does on a given laptop is to be seen on it.
- Models don't light the room, nor show in what is glossy, and the sun doesn't cast their shadow: only the soft one under them is drawn.
- The light follows neither the time nor the lamps one could want to switch.
- STL files have no unit. One made in inches looks 25 times too small in the room; that is a good time to [give it its size](PRINTING.md#giving-a-model-its-size).

## Where the code is

| File | Role |
| --- | --- |
| `src/application/service/workshop.hpp` | Which workshop suits some models, and where they are in it |
| `src/rendering/scene/workshop.hpp`, `furniture.hpp` | The room, and what stands in it |
| `src/rendering/scene/scene_mesh.hpp` | The shapes they are built from, and their finishes |
| `src/rendering/lights/baking.hpp` | The light in it |
| `src/rendering/lights/contact_shadow.hpp`, `src/geometry/section/footprint.hpp`, `src/geometry/occt/footprint.hpp` | The shadow under the models |
| `src/ui/framework/occt/workshop_scene.hpp`, `workshop_shader.hpp`, `drawing_quality.hpp` | Drawing it |

Tests: `tests/unit/application/workshop_test.cpp`, `tests/unit/rendering/workshop_test.cpp`, `tests/integration/ui/workshop_test.cpp`.
