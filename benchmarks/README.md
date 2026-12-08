# Benchmarks

Scenarios the performance CI runs on every PR and on every push to `dev`
(see the CI server's design doc). Each file is a batch script
(`application::workflow::BatchRunner`), run as:

```sh
splinter3D --batch benchmarks/<scenario>.json --report report.json
```

`report.json` holds the measurements of every step (format version in its
`format` field). The CI identifies a measurement by scenario file name, step
index and action, so **renumbering steps or renaming a file starts a new
series**: add steps at the end of a scenario, or add a new scenario.

## Scenarios

| File | What it exercises |
|---|---|
| `large-mesh.json` | Parallel STL import of a 1.4 GB mesh, transform, export, then clicking on it: the click index build and 1000 picks (`pick`) |
| `brep-conversion.json` | B-Rep conversion of several meshes |
| `many-models.json` | Many small imports, transform of all models, export, clear |

## Models

Paths are relative to this folder. `assets/stl/large/` is not in the repository
or the packages: fetch it with `scripts/fetch-assets.py` to run locally. The CI
server serves those files to the benchmark VM, which checks them against
`assets/stl/manifest.json`.

Scenarios write their exports next to themselves as `*.out.stl` (ignored by git).
