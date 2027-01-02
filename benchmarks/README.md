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
| `section-large.json` | Splitting the same 1.4 GB mesh for a common printer, writing the parts and the assembly guide |
| `section-large-as-cut.json` | The same without turning the parts: planning, cuts and joints only |
| `section-large-round-bed.json` | The same for a delta printer: fewer parts, larger ones, a round bed to fit |
| `section-large-many-parts.json` | The same for a small printer: many more parts and joints |
| `cut-and-union-large.json` | One cut of the 1.4 GB mesh along a tilted plane, then the union of two copies of it that go through each other |
| `section-small.json` | Ten splits of a small model: what does not depend on its size |
| `section-small-many-parts.json` | A small model in many parts: joints and plates rather than triangles |

## Models

Paths are relative to this folder. `assets/stl/large/` is not in the repository
or the packages: fetch it with `scripts/fetch-assets.py` to run locally. The CI
server serves those files to the benchmark VM, which checks them against
`assets/stl/manifest.json`.

Scenarios write their exports next to themselves, as `*.out.stl` files or `*.out`
folders (ignored by git).

## Running them here

```sh
# every scenario whose models are there
python3 scripts/run-benchmarks.py
# with and without the graphics card
python3 scripts/run-benchmarks.py section-large --runs 5 --gpu off --gpu auto
# two builds
python3 scripts/run-benchmarks.py many-models --bin before/splinter3D --bin build/bin/splinter3D
```

`run-benchmarks.py` runs each scenario several times, in turns between what it
compares, and prints the median, fastest and slowest time of each step, the
cores it kept busy, and the speedup over the first one. Each run starts with
empty scheduler profiles, so the user's are neither used nor changed. Use an
optimised build (`--releasemode`) and an idle machine.

## Sectioning

Two sets, for two questions:

- **How long does a model take?** The `section-*` scenarios above, through the
  real application.
- **Which step takes it, and does it scale?** A hidden test times each step on
  1, 4, 16... threads and on every graphics processor, on balls of 33,000 to
  2 million triangles, without any file:

  ```sh
  build/bin/splinter3D_unit_tests "[section][perf]"
  ```

Results and what to make of them: [`docs/SECTIONING.md`](../docs/SECTIONING.md#speed).
