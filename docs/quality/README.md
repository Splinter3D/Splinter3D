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

Needs `clang-tidy` and `cppcheck` (macOS: `brew install llvm cppcheck`; Debian/Ubuntu: `apt install clang-tidy cppcheck`). Set `$CLANG_TIDY` or `$CPPCHECK` to use a specific binary. `--jobs N` limits parallelism, `--output DIR` writes elsewhere.

### Reading a comparison

- **Findings fixed / introduced** match findings by tool, file, check and message, not by line, so code moving inside a file does not count as a change.
- **Findings per 1,000 lines** is the number to follow: the code base grows, so the total alone says little.
- A comparison warns **"Not directly comparable"** when the tool versions or the configuration differ from the older report. Part of the difference then comes from the setup. To keep reports comparable until May, run them with the same tool versions as the baseline (clang-tidy 23.1, cppcheck 2.22) and change `.clang-tidy` only on purpose, saying so in the PR.

Commit the reports that matter (the baseline, one per milestone, the final one in May); intermediate runs can stay local.

## Debt log

Technical debt is anything in the code that works but costs us: bugs waiting to happen, slowness, effort every time someone touches it.

1. **Log it** as a GitHub issue with the [*Tech debt* template](https://github.com/Splinter3D/Splinter3D/issues/new?template=tech_debt.md): area, impact (High / Medium / Low), estimate (S / M / L), origin (a report and check, a review, a measurement...), description and proposed fix. The template adds the `tech-debt` label.
2. **Pay it back** in a PR that closes the issue (`Closes #123`).
3. **Regenerate the log** with `python3 scripts/debt-log.py` (needs the GitHub CLI, logged in) and commit `DEBT.md`, typically together with a new report.

Not every finding is debt: a report lists hundreds of small findings, while the debt log holds the items worth planning, often grouping many findings of one check.
