# Code quality

How we measure the quality of `src/` over time, and how we track technical debt.

| | |
| --- | --- |
| Baseline | [2026-12-04](reports/2026-12-04/summary.md): 495 findings, 38 per 1,000 lines of code, 12 functions above the complexity or size thresholds |
| Debt log | [DEBT.md](DEBT.md), generated from the GitHub issues labelled `tech-debt` |

## Static analysis reports

Two analysers run on every translation unit of `src/`, through the compile database CMake writes when the project is configured:

- **clang-tidy**, with the checks in [`.clang-tidy`](../../.clang-tidy) (bug-prone constructs, performance, modernisation, readability, C++ Core Guidelines). It also flags functions whose cognitive complexity is over 25 or that are over 80 lines, 60 statements, 6 parameters or 4 nesting levels.
- **cppcheck**, with the options in [`scripts/quality/runners.py`](../../scripts/quality/runners.py) (warnings, style, performance, portability).

### Run it

```bash
scripts/build.sh --skip-build          # once, if build/compile_commands.json does not exist yet
python3 scripts/quality-report.py --compare docs/quality/reports/2026-12-04
```

It takes about 10 seconds and never builds anything. It writes `docs/quality/reports/<today>/`:

| File | Content |
| --- | --- |
| `summary.md` | The report: overview, changes since the compared report, findings per layer, category and check, the functions above the thresholds |
| `metrics.json` | The same numbers, with the commit, the tool versions and a hash of the configuration |
| `findings.json` | Every finding: tool, file, line, check, severity, message |
| `clang-tidy.txt`, `cppcheck.xml` | Raw tool output |

Needs `clang-tidy` and `cppcheck` (macOS: `brew install llvm cppcheck`; Debian/Ubuntu: `apt install clang-tidy cppcheck`; Windows: below). Set `$CLANG_TIDY` or `$CPPCHECK` to use a specific binary. `--jobs N` limits parallelism, `--output DIR` writes elsewhere.

#### On Windows

`winget install Cppcheck.Cppcheck` installs cppcheck, and the *C++ Clang tools for Windows* component of the Visual Studio installer brings clang-tidy. Neither is added to the `PATH`: say where they are, for the gate below too, which skips when it does not find them. With the Visual Studio 2022 Build Tools, in PowerShell:

```powershell
$env:CPPCHECK = "$env:ProgramFiles\Cppcheck\cppcheck.exe"
$env:CLANG_TIDY = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\VC\Tools\Llvm\x64\bin\clang-tidy.exe"
```

The system's headers make clang-tidy slower there: count a few minutes for a whole report.

### Reading a comparison

- **Findings fixed / introduced** match findings by tool, file, check and message, not by line, so code moving inside a file does not count as a change.
- **Findings per 1,000 lines** is the number to follow: the code base grows, so the total alone says little.
- A comparison warns **"Not directly comparable"** when the tool versions or the configuration differ from the older report. Part of the difference then comes from the setup. To keep reports comparable until May, run them with the same tool versions as the baseline (clang-tidy 23.1, cppcheck 2.22) and change `.clang-tidy` only on purpose, saying so in the PR.

Commit the reports that matter (the baseline, one per milestone, the final one in May); intermediate runs can stay local.

## Not adding debt: the gate

`scripts/quality-gate.py` checks that a change adds no findings. It analyses each changed C++ file of `src/` twice, with the same tools and `.clang-tidy`: as it is now, and as it was before the change. A finding only the new version has is new debt; findings fixed are counted too. Matching ignores line numbers, so moving code is not a change. A changed header is analysed through one `.cpp` that includes it.

It runs:

- **before each commit**, as the `quality_gate` pre-commit hook, on the C++ files being committed (compared with `HEAD`). It needs `build/compile_commands.json` and the two tools, and skips with a warning without them. It takes a few seconds per file; `SKIP=quality_gate git commit ...` skips it once, the PR check still runs.
- **on every PR into `dev` or `main`**, as the *Static analysis gate* check ([`quality-gate-on-pr.yml`](../../.github/workflows/quality-gate-on-pr.yml)), on everything the PR changes compared with its base branch. New findings show as annotations on the diff.
- **by hand**: `python3 scripts/quality-gate.py` (what this branch changed since `origin/dev`), `--base origin/main`, or a list of files with `--base HEAD`.

When it fails, fix the findings. If one is wrong, silence that line only and say why, so a reviewer can judge it: `// NOLINT(check-name): reason` for clang-tidy, `// cppcheck-suppress checkName` on the line above for cppcheck. Debt that has to go in anyway gets an issue (below), and a suppression that points to it.

The gate sees the files compiled on the platform it runs on (Linux for the PR check, yours for the hook): it lists a file compiled only on another platform as not analysed. Since it compares two versions analysed in the same run, the platform and the tool versions do not change its verdict.

## Debt log

Technical debt is anything in the code that works but costs us: bugs waiting to happen, slowness, effort every time someone touches it.

1. **Log it** as a GitHub issue with the [*Tech debt* template](https://github.com/Splinter3D/Splinter3D/issues/new?template=tech_debt.md): area, impact (High / Medium / Low), estimate (S / M / L), origin (a report and check, a review, a measurement...), description and proposed fix. The template adds the `tech-debt` label.
2. **Pay it back** in a PR that closes the issue (`Closes #123`).
3. **The log updates itself**: when a `tech-debt` issue is labelled, edited, closed or reopened (and every Monday), `.github/workflows/debt-log.yml` regenerates `DEBT.md` and opens or updates the PR `chore(docs): update DEBT.md` from `chore/debt-log` into `dev`; review and merge it. To regenerate by hand: `python3 scripts/debt-log.py` (needs the GitHub CLI, logged in), or run the workflow from the Actions tab.

Not every finding is debt: a report lists hundreds of small findings, while the debt log holds the items worth planning, often grouping many findings of one check.
