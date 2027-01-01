# scripts/

Developer tooling: building the project, formatting code, checking versions/locales, and bootstrapping local git hooks. Nothing here ships with the application.

## Contents

- `Build/` - the Python build system invoked by `build.sh`/`build.ps1`. See `Build/README.md` for its internal structure.
- `build.sh` - Unix entry point: picks a compatible Python interpreter (3.10+) and runs `Build/build.py` with the given arguments.
- `build.ps1` - Windows entry point: same role as `build.sh`, using PowerShell.
- `style.sh` - formats (or checks) all `.cpp`/`.hpp` files under `src/` and `include/` with `clang-format`, via `style.sh.d/run.sh`.
- `style.sh.d/run.sh` - implementation sourced by `style.sh`; not meant to be called directly.
- `check-versions.sh` - verifies that `vcpkg.json`'s `version-semver` matches the latest git tag (or a given tag), and can fix it in place.
- `quality-report.py` - static analysis report of `src/` (clang-tidy with `.clang-tidy`, cppcheck) on the existing compile database, written to `docs/quality/reports/<date>/`; `--compare` diffs it against an earlier report.
- `quality-gate.py` - fails when a change adds clang-tidy / cppcheck findings to the C++ files of `src/` it touches, comparing each with its version in the base commit. Run by the `quality_gate` pre-commit hook and by `quality-gate-on-pr.yml`.
- `debt-log.py` - writes `docs/quality/DEBT.md` from the GitHub issues labelled `tech-debt`; leaves the file as is when only its date would change. Run by `.github/workflows/debt-log.yml`.
- `quality/` - the parsers, metrics, gate logic and rendering behind these scripts, and their tests.
- `check-locales.py` - verifies that every JSON file in `assets/locale/` exposes the same keys and `{placeholder}` sets as the reference (first) locale file.
- `check-architecture.py` - fails when a file in `src/` includes a layer or a library its layer may not use (rules: `architecture/rules.json`).
- `generate-architecture.py` - writes the architecture diagram (`.excalidraw`) from `src/` and `architecture/rules.json`.
- `architecture/` - the layer rules (`rules.json`), the include scanner (`scan.py`) and diagram builder (`diagram.py`) behind both scripts, and their tests.
- `run-benchmarks.py` - runs the scenarios of `benchmarks/` several times and prints the time of each step, on the processor, on each GPU, or on several builds side by side (see `benchmarks/README.md`).
- `bootstrap-pre-commit.sh` - installs `pre-commit` if missing, registers the `pre-commit`/`pre-push` git hooks, and runs all hooks once against the repo.

## Usage

### Building

```bash
scripts/build.sh [options]      # Unix
scripts/build.ps1 [options]     # Windows
```

Both scripts only pick a Python interpreter and change directory before forwarding all arguments to `Build/build.py`; see `Build/README.md` for the available flags (`--tests`, `--clean`, `--rebuild`, `--ci`, etc.).

### Formatting C++ sources

```bash
scripts/style.sh            # format all files (default behavior)
scripts/style.sh --check    # check formatting without modifying files
scripts/style.sh --fix      # explicit format (same as no argument)
scripts/style.sh --help
```

### Version consistency

```bash
scripts/check-versions.sh            # compare vcpkg.json against the latest git tag
scripts/check-versions.sh v1.2.3     # compare against an explicit tag instead
scripts/check-versions.sh --fix      # align vcpkg.json to the SCM version on mismatch
```

Used by `prepare-release-pr.yml` (see `.github/workflows/README.md`) to keep `vcpkg.json` in sync with the release tag.

### Code quality

```bash
python3 scripts/quality-report.py --compare docs/quality/reports/2026-12-04   # report + changes since the baseline
python3 scripts/quality-gate.py                                              # new findings in what this branch changed since origin/dev?
python3 scripts/debt-log.py                                                  # regenerate docs/quality/DEBT.md
```

Never builds: needs `build/compile_commands.json` (written when the project is configured), `clang-tidy` and `cppcheck`. How to read and commit reports, and how to log debt: `docs/quality/README.md`. Tests: `python3 -m unittest discover -s scripts/quality/tests -t scripts`

### Locale consistency

```bash
python3 scripts/check-locales.py
```

Run from the repository root. Exits non-zero if any `assets/locale/*.json` file has missing/extra keys, a type mismatch, or a placeholder mismatch relative to the first file (alphabetically) in `assets/locale/`.

### Architecture rules

```bash
python3 scripts/check-architecture.py
```

Reads every `#include` of `src/**/*.{hpp,cpp,h,inl}` and checks it against `architecture/rules.json`, the source of truth for the layer dependency rules (the layer READMEs and discussion #135 describe them in prose; when they differ, `rules.json` is what is enforced). Each file belongs to its first folder under `src/`; an include starting with a layer name points at that layer (`"ui/x.hpp"` or `<ui/x.hpp>`: `src/` is on the include path), other quoted includes are resolved against the including file's folder. Two libraries are restricted: OpenCASCADE (`<*.hxx>`) to `src/geometry/` and `src/ui/framework/occt/`, wxWidgets (`<wx/...>`) to `src/ui/` and `src/app/`. Prints `file:line: ui/ -> geometry/ (not allowed)` for each violation and exits non-zero if there is any. Runs in pre-commit (`check_architecture`).

A `//`-commented include is ignored, but one inside `#if 0` or `/* */` still counts. Needs only Python 3.9+ (the hook runs the system `python3`). Tests: `python3 -m unittest discover -s scripts/architecture/tests -t .`

### Architecture diagram

```bash
python3 scripts/generate-architecture.py [--output PATH] [--title TEXT]
```

Writes the diagram posted in the architecture discussion (#135), by default to `docs/architecture/Architecture_Splinter3D_<branch>_<DD_MM_YYYY>.excalidraw` (gitignored; `/` in the branch name becomes `-`). Open it on excalidraw.com to look at it or export a PNG. Top right, the layer graph: one box per layer and per library in use, one arrow per dependency found in the `#include`s, forbidden ones dashed red. `app/` may include everything, so only its arrows to the next row are drawn; an allowed arrow that would cross a box is listed under the graph instead. Below, the folder tree: top-level folders one level deep, `src/` in full, the files of each folder grouped by name (`shape.cpp` + `shape.hpp` -> `shape`), notes taken from the bullets of the layer READMEs. Green: folder with code, yellow: empty (`.gitkeep` only), red: holds a file that breaks a rule. The default title has the branch and today's date; everything else depends only on the code, so two runs give the same file.

### Pre-commit hooks

```bash
scripts/bootstrap-pre-commit.sh
```

One-time setup for new contributors: installs `pre-commit`, wires it to the `pre-commit`/`pre-push` git hooks (see `.pre-commit-config.yaml`), then runs it once on the whole repo.
