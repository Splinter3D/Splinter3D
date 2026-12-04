# src/ — architecture

Splinter3D is organized into layers. The fundamental rule: **a layer only includes the layers below it**, never one above it. The rules come from the architecture decision record in [discussion #135](https://github.com/Splinter3D/Splinter3D/discussions/135); a change to them is discussed there first (see the [contribution guide](../.github/CONTRIBUTING.md#scope-of-the-opening)).

```
app/            startup and assembly: builds and wires everything
   ↓
ui/             presentation: windows, panels, toolbars, the 3D viewer widget
   ↓
application/    use cases: tasks and services that drive the domain
   ↓                   ↘
core/                  rendering/ ──→ geometry/
UI ↔ logic, state,     display        business domain
events                 primitives     (pure)
   ↓
platform/       OS-related concerns: files, settings, logging, threads, benchmark, telemetry
```

| Layer | May include | Notes |
| --- | --- | --- |
| `app/` | every layer | Startup only. Business logic or data managers do not belong here. |
| `ui/` | `application/`, `core/`, `platform/` | Never calls `geometry/` or `rendering/` directly: it triggers `application/` tasks and observes `core/` state and events. |
| `application/` | `geometry/`, `rendering/`, `core/`, `platform/` | Orchestrates the domain; runs heavy work through the `platform/threading` Dispatcher. |
| `core/` | `platform/` | The gateway between `ui/` and the logic below it, not a catch-all. |
| `rendering/` | `geometry/`, `core/` | Display primitives (colours, palettes...) built on the domain types. |
| `geometry/` | nothing from `src/` | The pure business domain: only the standard library and OpenCASCADE. |
| `platform/` | nothing from `src/` | Knows nothing about the layers above it: a settings class never includes a UI header. |

Two libraries are kept inside a few folders, so they can be replaced without touching the rest:

- **OpenCASCADE** (`<*.hxx>`): `geometry/` and `ui/framework/occt/` only.
- **wxWidgets** (`<wx/...>`): `ui/` and `app/` only.

## Layer guides

Each layer has its own README explaining what goes there and why:

- [app/](app/README.md)
- [ui/](ui/README.md): [windows](ui/windows/README.md), [layouts](ui/layouts/README.md), [panels](ui/panels/README.md), [menus](ui/menus/README.md), [toolbars](ui/toolbars/README.md)
- [application/](application/README.md)
- [core/](core/README.md)
- [geometry/](geometry/README.md)
- [rendering/](rendering/README.md)
- [platform/](platform/README.md): [threading](platform/threading/README.md)

## Outside src/

- [`tests/`](../tests/README.md): `unit/`, `integration/` and `end_to_end/` suites that mirror these layers.
- `third_party/`: libraries vendored directly into the repository (not installed through vcpkg).
- [`scripts/`](../scripts/README.md): build system and developer tooling.
