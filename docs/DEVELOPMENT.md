# Development guide

Everything you need to build Splinter3D, run its tests and find your way in the code. To propose a change, read the [contribution guide](../.github/CONTRIBUTING.md) as well.

## Prerequisites

The build script checks for these tools and stops with a clear message if one is missing. The C++ libraries (wxWidgets, OpenCASCADE, libcurl, nlohmann-json, Clipper2, Catch2...) are **not** prerequisites: vcpkg downloads and builds them on the first run. That first build takes a long time (OpenCASCADE is large); later builds reuse them.

| Platform | Install |
| --- | --- |
| All | Git, CMake, Python 3.10 or newer |
| macOS | Xcode Command Line Tools (`xcode-select --install`), then `brew install cmake ninja pkg-config` |
| Linux (Debian/Ubuntu) | `sudo apt-get install build-essential cmake ninja-build pkg-config git xz-utils libxinerama-dev libxcursor-dev xorg-dev libglu1-mesa-dev autoconf autoconf-archive automake libtool libltdl-dev` (add `xvfb xauth libgl1-mesa-dri` to run the GUI tests without a display) |
| Windows | Visual Studio 2022 (or its Build Tools) with the *Desktop development with C++* workload, which brings MSVC, CMake and Ninja |

The same lists are what CI installs: [`.github/workflows/scripts/`](../.github/workflows/scripts).

## Build

```bash
scripts/build.sh            # Windows: scripts/build.ps1
build/bin/splinter3D        # run it
```

Useful flags (full list: `python3 scripts/Build/build.py --help`, details in [`scripts/Build/README.md`](../scripts/Build/README.md)):

| Flag | Effect |
| --- | --- |
| `--tests` | Build every test suite and run them (see [Tests](#tests)) |
| `--coverage` | With `--tests`: instrumented build and a coverage report in `build/test-output/` |
| `--release` | Release build, as shipped (settings and profiles in the user's folders) |
| `--ci` | No interactive prompts |
| `--clean` / `--fclean` | Remove `build/` / also remove build artifacts from the repository |
| `--skip-configure` | Rebuild without re-running CMake |

A dev build (without `--release`) shows "(Dev Build)" in its title and keeps its settings and profiles in `dev-data/` at the repository root, so it never touches an installed release.

## Tests

```bash
scripts/build.sh --tests                 # unit → integration → end-to-end
cd build && ctest -L unit                # one suite (unit, integration or e2e)
build/bin/splinter3D_unit_tests "[scene]"   # Catch2 tag filter
```

Three suites mirror the layers of `src/`: **unit** (one class at a time, no window), **integration** (several layers inside a real wxWidgets app and 3D viewer) and **end-to-end** (the real executable, from the outside, in Python). On a Linux machine without a display they run under `xvfb-run` automatically. Everything about them is in [`tests/README.md`](../tests/README.md).

New code comes with tests in the suite that matches what it exercises.

## Before you push

Install the git hooks once:

```bash
scripts/bootstrap-pre-commit.sh
```

They run on every commit the same checks as CI ([`.pre-commit-config.yaml`](../.pre-commit-config.yaml)): C++ formatting with clang-format ([`scripts/style.sh`](../scripts/README.md)), JSON/YAML validity, trailing whitespace, version consistency, and a refusal to commit directly on `main` or `dev`.

Other checks you can run by hand:

```bash
scripts/style.sh                  # format all C++ sources (--check to only verify)
python3 scripts/check-locales.py  # every assets/locale/*.json has the same keys and placeholders
```

## Find your way in the code

Start with [`src/README.md`](../src/README.md): it explains the layers (`app/`, `ui/`, `application/`, `core/`, `geometry/`, `rendering/`, `platform/`) and what each may include. Every layer has its own README. A few entry points:

| You want to... | Look at |
| --- | --- |
| See how the app starts and is wired | `src/app/bootstrap/` |
| Add a window, panel, menu or toolbar | [`src/ui/`](../src/ui/README.md) and its sub-READMEs |
| Add an operation on models (import, export, convert...) | `src/application/tasks/`, run through the Dispatcher |
| Change how models are split, or add a joint type | [`docs/SECTIONING.md`](SECTIONING.md#adding-a-joint-type) |
| Change the room models are shown in, or add furniture | [`docs/WORKSHOP.md`](WORKSHOP.md#changing-it) |
| Change painting or 3MF files, or add a slicer | [`docs/PRINTING.md`](PRINTING.md#what-is-in-the-files) |
| Change the look of the app | [`src/ui/README.md`](../src/ui/README.md#the-look) |
| Add a printer | `assets/printers/catalog.json` ([format](SECTIONING.md#the-printer-catalog)) |
| Run heavy work in parallel | [`src/platform/threading/README.md`](../src/platform/threading/README.md) |
| Measure what an operation costs | `src/platform/benchmark/benchmark.hpp` (`measure()`) |
| Add a setting | `platform::settings::SettingsRegistry` ([`src/platform/README.md`](../src/platform/README.md)) |
| Add or fix a translation | `assets/locale/<lang>.json` (English is the reference) |

### Environment variables

Mostly used by the tests; handy when debugging.

| Variable | Effect |
| --- | --- |
| `SPLINTER3D_SETTINGS` | Settings file to use instead of the default one |
| `SPLINTER3D_PROFILES` | Dispatcher scalability profiles file |
| `SPLINTER3D_TELEMETRY_DIR` | Folder for the telemetry spool |
| `SPLINTER3D_TELEMETRY_URL` | Telemetry endpoint (e.g. a local backend) |
| `SPLINTER3D_BIN` | Executable the end-to-end tests run |
| `SPLINTER3D_LARGE_STL` | Model used by the hidden `[perf]` test (`build/bin/splinter3D_integration_tests "[perf]"`) |

Large sample models: `python3 scripts/fetch-assets.py` (see the [README](../README.md#sample-models)).

## API documentation

Public headers are documented with Doxygen comments (`@brief`, `@param`, `@return`, `@code`...). Generate the HTML reference with:

```bash
doxygen Doxyfile          # writes build/docs/html/index.html
```

When you add or change a public class or function, document it in the header the same way: what it does, its parameters, what it returns, what it throws, and on which thread it may be called when that matters. Example:

```cpp
/**
 * @brief Spools one sample of `operation` if telemetry is enabled.
 * Never throws, never blocks on the network.
 */
void record(std::string_view operation, const benchmark::Report& report, Attributes attributes = {}) noexcept;
```

## Docker

The [`Dockerfile`](../Dockerfile) builds the app in a Debian image and serves it through noVNC: `docker compose build --no-cache && docker compose up -d`, then open <http://localhost:6080/vnc.html>. Useful to try a Linux build from macOS or Windows.

## Releases

Contributors have nothing to do: maintainers release from CI. Each merge into `dev` opens a release PR, and merging it publishes a release candidate (`vX.Y.Z-rc.N`); merging `dev` into `main` publishes a stable release. The full flow is described in [`.github/workflows/README.md`](../.github/workflows/README.md).
