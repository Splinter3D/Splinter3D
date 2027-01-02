# UI/

Everything related to visual presentation. Based on wxWidgets.

## Content

- `windows/` - full windows (`MainWindow`, `SettingsWindow`, `AboutWindow`). One window = one clear, self-contained UI flow.
- `panels/` - workspaces within a window (`ExplorerPanel`, `ViewerPanel`, `PropertyPanel`, `ConsolePanel`).
- `layouts/` - spatial organization of widgets (`MainLayout`, `ViewerLayout`...).
- `menus/` - drop-down menus used when a feature is too small to warrant its own window.
- `toolbars/` - button/icon bars (New, Open, Save, Undo...).
- `dialogs/` - transient pop-ups (`OpenDialog`, `SaveDialog`, `ExportDialog`, `SettingsDialog`).
- `widgets/` - reusable basic components (`button`, `combo_box`, `slider`...), containing no business logic.
- `framework/`
  - `wx/` - everything wrapping wxWidgets (`Events/`, `Helpers/`, `IDs/`, `Builders/`).
  - `occt/` - widgets for integrating OCCT into the UI (not to be confused with `rendering/occt/`, which is the rendering engine).

## The look

The app looks like [splinter3d.com](https://splinter3d.com): its colours, its cards with round corners, its orange buttons, dark or light. *Settings > General > Theme* picks which, or follows the system.

`framework/wx/theme/`:

- `palette.hpp` - `Palette`: every colour there is, with the name it has in the website's style sheets. If the website changes, this is the one place to change. Widgets name no colour of their own.
- `theme_manager.hpp` - `ThemeManager`: `start()` is called once, before the first window; `apply(window)` colours a window and all it holds. Call it after adding controls to a window that was built already.
- `control_painter.hpp` - on Windows, buttons, check boxes, drop-down lists and the frames of fields are drawn by the app over what the system would draw. What they do is the system's still: keys, focus, screen readers. Elsewhere, controls are the system's, in these colours.

What a class can't tell, a role does: `ThemeManager::setRole(button, Role::Primary)` for the button of what one came to do (one in a page at most), `Role::Card` for a panel that groups things, `Heading`, `Muted` for hints.

What draws itself (`Timeline`, `StageBar`, the 3D view's background) takes its colours from `ThemeManager::get().palette()` each time it is painted.

On Windows, going from dark to light can wait for the next start: the system's own parts (menus, scroll bars, title bars) stay dark once they are. The app says so.

## Dependency Rule

`ui/` never directly references `geometry/` or `rendering/`. To trigger a business action, it goes through `application/` (e.g., `application/commands/`). To update itself (state, selection, notifications), it observes `core/`.

## Pending Decision

`ui/framework/occt/` and `rendering/occt/` share the same name despite having different roles-if you keep both, rename one of them (e.g., `occt_widgets/`) to avoid confusion when reviewing the code later.
