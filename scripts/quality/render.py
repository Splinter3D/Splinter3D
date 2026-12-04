"""summary.md of a report."""

from __future__ import annotations

from typing import List, Optional

from .findings import Finding
from .metrics import COMPLEXITY_CHECKS

TOP_CHECKS = 30


def _table(header: List[str], rows: List[List[object]]) -> str:
    lines = ["| " + " | ".join(header) + " |", "| " + " | ".join("---" for _ in header) + " |"]
    lines += ["| " + " | ".join(str(cell) for cell in row) + " |" for row in rows]
    return "\n".join(lines)


def _delta(before: float, after: float) -> str:
    diff = round(after - before, 2)
    if diff == int(diff):
        diff = int(diff)
    return f"+{diff}" if diff > 0 else str(diff)


def render_summary(metrics: dict, findings: List[Finding], comparison: Optional[dict]) -> str:
    f = metrics["findings"]
    tools = ", ".join(f"{name} ({version})" for name, version in metrics["tools"].items())
    state = metrics["git"]
    commit = f"`{state['commit']}` on `{state['branch']}`" + (" (uncommitted changes in src/)" if state["dirty"] else "")
    out = [
        f"# Static analysis report: {metrics['date']}",
        "",
        _table(
            ["", ""],
            [
                ["Commit", commit],
                ["Tools", tools],
                ["Configuration", f"`.clang-tidy` + cppcheck options, hash `{metrics['config_hash']}`"],
                ["Scope", f"`src/`: {metrics['analysed_files']} translation units, {metrics['loc']['total']} lines of code"],
                ["Not analysed", ", ".join(f"`{p}`" for p in metrics["failed_files"]) or "none"],
            ],
        ),
        "",
        "## Overview",
        "",
        _table(
            ["Indicator", "Value"],
            [
                ["Findings", f["total"]],
                ["Findings per 1,000 lines of code", f["per_kloc"]],
                ["Functions above the complexity or size thresholds", metrics["complex_functions"]],
            ]
            + [[f"Findings from {tool}", count] for tool, count in f["by_tool"].items()],
        ),
    ]

    if comparison:
        out += ["", "## Changes since " + str(comparison["against"]["date"]), ""]
        if comparison["setup_changes"]:
            out += [
                "> **Not directly comparable:** the "
                + " and ".join("tool versions" if c == "tools" else "configuration" for c in comparison["setup_changes"])
                + " changed since that report, so part of the difference comes from the setup, not the code.",
                "",
            ]
        rows = [
            ["Lines of code", *comparison["loc"], _delta(*comparison["loc"])],
            ["Findings", *comparison["total"], _delta(*comparison["total"])],
            ["Findings per 1,000 lines", *comparison["per_kloc"], _delta(*comparison["per_kloc"])],
            ["Complex functions", *comparison["complex_functions"], _delta(*comparison["complex_functions"])],
        ]
        out += [
            _table(["Indicator", f"{comparison['against']['date']} (`{comparison['against']['commit']}`)", metrics["date"], "Change"], rows),
            "",
            f"{comparison['fixed']} findings fixed, {comparison['introduced']} introduced.",
        ]
        if comparison["by_check"]:
            changed = sorted(comparison["by_check"].items(), key=lambda item: item[1][1] - item[1][0])
            out += ["", _table(["Check", "Before", "After", "Change"], [[f"`{c}`", b, a, _delta(b, a)] for c, (b, a) in changed])]

    out += [
        "",
        "## By layer",
        "",
        _table(
            ["Layer", "Lines of code", "Findings", "Per 1,000 lines"],
            [
                [f"`{layer}/`", metrics["loc"]["by_layer"][layer], data["count"], data["per_kloc"]]
                for layer, data in sorted(f["by_layer"].items(), key=lambda item: -item[1]["per_kloc"])
            ],
        ),
        "",
        "## By category",
        "",
        _table(["Category", "Findings"], [[name, count] for name, count in f["by_category"].items()]),
        "",
        f"## Most frequent checks (top {TOP_CHECKS})",
        "",
        _table(["Check", "Findings"], [[f"`{check}`", count] for check, count in list(f["by_check"].items())[:TOP_CHECKS]]),
    ]

    complex_functions: dict = {}
    for x in findings:
        if x.check in COMPLEXITY_CHECKS:
            complex_functions.setdefault((x.file, x.line), []).append(x.message)
    if complex_functions:
        out += [
            "",
            "## Functions above the thresholds",
            "",
            _table(
                ["Location", "Finding"],
                [[f"`{file}:{line}`", "; ".join(messages)] for (file, line), messages in sorted(complex_functions.items())],
            ),
        ]

    out += [
        "",
        "## Files",
        "",
        "- `findings.json`: every finding (tool, file, line, check, severity, message).",
        "- `metrics.json`: the numbers above, with the setup they were measured with.",
        "- `clang-tidy.txt`, `cppcheck.xml`: raw tool output.",
        "",
        "Reproduce with `python3 scripts/quality-report.py` (see `docs/quality/README.md`).",
        "",
    ]
    return "\n".join(out)
