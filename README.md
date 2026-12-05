# Splinter3D

**Prepare large 3D models for printing: open them, inspect them, and (soon) split them into parts that fit your printer.**

[Website](https://splinter3d.com) · [Download](https://github.com/Splinter3D/Splinter3D/releases) · [Discussions](https://github.com/Splinter3D/Splinter3D/discussions) · [Contributing](.github/CONTRIBUTING.md)

<!-- TODO: screenshot of the main window with a model loaded (docs/images/main-window.png) -->

## Status

Splinter3D is in early development (0.x): expect missing features and breaking changes between versions.

What works today:

- Import and export STL files (ASCII and binary), including very large meshes (tens of millions of triangles), loaded in parallel.
- Convert a mesh to an exact B-Rep solid, on demand.
- 3D viewer: orbit, pan, zoom, selection and multi-selection, show/hide, move and rotate gizmo.
- Undo/redo of scene edits.
- Settings panel, interface in English, French, German and Spanish.
- Windows, macOS and Linux, on x64 and arm64.

Coming next: splitting a model into printable parts, assembly guides and part optimisation (see [splinter3d.com](https://splinter3d.com)).

## Install

### Download a release

Packages for every platform are attached to each [GitHub release](https://github.com/Splinter3D/Splinter3D/releases), with a `.sha256` checksum:

| Platform | Package |
| --- | --- |
| Windows (x64, arm64) | `splinter3D-<version>-windows-<arch>.zip`: unzip and run `splinter3D.exe` |
| macOS (Apple Silicon) | `splinter3D-<version>-macos-arm64.dmg`: open it and drag Splinter3D to Applications (signed and notarised) |
| Linux (x64, arm64) | `splinter3D-<version>-linux-<arch>.tar.xz`: extract and run `splinter3D` |

Versions tagged `-rc.N` are release candidates from the `dev` branch; the others are stable releases from `main`.

### Run it in Docker

The prebuilt image runs the app in a container and shows it in your browser through noVNC:

```bash
docker compose -f docker-compose-prebuilt.yml up -d
```

Then open <http://localhost:6080/vnc.html>. To build the image from your checkout instead: `docker compose build --no-cache && docker compose up -d`.

### Build from source

```bash
git clone https://github.com/Splinter3D/Splinter3D.git
cd Splinter3D
scripts/build.sh          # Windows: scripts/build.ps1
```

The script checks the tools it needs, installs the C++ dependencies with vcpkg (wxWidgets, OpenCASCADE...) and builds `build/bin/splinter3D`. The first build takes a while. Prerequisites and options: [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

### Sample models

Large test models are not stored in the repository. Download them with:

```bash
python3 scripts/fetch-assets.py --list    # what is available
python3 scripts/fetch-assets.py           # download everything into assets/stl/large/
```

## Privacy

Splinter3D can send anonymous performance measurements (how long operations take, on which kind of hardware) to help us make it faster. It is **off by default** and only turned on from *Settings > Privacy*. No file names, paths, model data or identifiers are sent. Details: <https://perf.splinter3d.com/privacy>.

## Contributing

Contributions are welcome: bug reports, ideas, translations, documentation and code.

- [Contribution guide](.github/CONTRIBUTING.md): how to propose a change, and what to discuss with us first.
- [Development guide](docs/DEVELOPMENT.md): set up, build, test and find your way in the code.
- [Architecture](src/README.md): the layers of `src/` and the rules between them.
- [Code of conduct](.github/CODE_OF_CONDUCT.md) · [Security policy](.github/SECURITY.md)

Questions and ideas go to [GitHub Discussions](https://github.com/Splinter3D/Splinter3D/discussions).

## Licence

Splinter3D is released under the [MIT licence](LICENSE.md).
