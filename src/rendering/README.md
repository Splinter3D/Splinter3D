# rendering/

Handles display, not the decision of what to display. Answers the question "how do we draw," never "why do we draw this."

## Contents

- `renderer/` - rendering engine and renderer-independent display values such as `Color` and `Palette`.
  - `figure.hpp` - `Figure`: a mesh ready to be drawn, with coarser versions of it for small pictures.
  - `illustrator.hpp` - `draw()`: technical drawings of figures (flat colours, outlines, lines hidden by what is in front, where to write names), on the processor: no window, no OpenGL. The same picture on any machine and any number of threads.
- `camera/` - position, projection, and camera controls. `orthographic_camera.hpp` is the one of the drawings above.
- `document/` - writing files for people. `pdf.hpp`: `Page` (shapes, text, pictures, in mm from the top left) and `toPdf()`, with the fonts every reader has (western European letters); `zip.hpp`: `ZipWriter`, zip archives written as they come, on several threads; `deflate.hpp`: the compression both use. No library. Used by `application::service::assemblyGuide()` and `writePrintFile()`.
- `scene/` - the workshop models are shown in, built by code: `workshop.hpp` (`buildWorkshop()`, and which pieces to leave out from where the eye is), `furniture.hpp`, `scene_mesh.hpp` (the shapes they are made of, and their finishes). Triangles for whoever draws them: no OpenGL here. See [`docs/WORKSHOP.md`](../../docs/WORKSHOP.md).
- `lights/` - light worked out on the processor: `baking.hpp`, once for a room, into the corners of its meshes; `contact_shadow.hpp`, the soft shadow under what stands on the ground.
- `occt/` - C++ library used for CAD via OpenGL (not to be confused with `ui/framework/occt/`, which deals with integrating OCCT widgets into the UI).

The first OpenCascade integration lives in `geometry/occt`, where CAD shapes
are owned and imported. Rendering can consume that boundary later through
`rendering/occt`; the renderer must not make STL parsing or CAD decisions.

## Dependency Rule

`rendering/` depends on `geometry/` (to know what to draw) and `core/` (interfaces), but never on `ui/` or `application/`.
