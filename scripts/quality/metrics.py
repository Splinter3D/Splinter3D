"""Lines of code, finding counts and the comparison between two reports."""

from __future__ import annotations

import json
import subprocess
from collections import Counter
from pathlib import Path
from typing import Dict, Iterable, List, Optional

from .findings import Finding, layer_of

SCHEMA = 1
SOURCE_SUFFIXES = (".cpp", ".hpp", ".h", ".inl")
# clang-tidy checks counted as "functions too complex / too long"
COMPLEXITY_CHECKS = ("readability-function-cognitive-complexity", "readability-function-size")


def code_lines(text: str) -> int:
    """Lines that hold code: not blank, not only a comment (//, /* ... */ blocks, Doxygen)."""
    count = 0
    in_block = False
    for raw in text.splitlines():
        line = raw.strip()
        if in_block:
            if "*/" not in line:
                continue
            in_block = False
            line = line.split("*/", 1)[1].strip()
        if not line or line.startswith("//"):
            continue
        if line.startswith("/*"):
            if "*/" not in line:
                in_block = True
                continue
            line = line.split("*/", 1)[1].strip()
            if not line or line.startswith("//"):
                continue
        count += 1
    return count


def tracked_sources(root: Path, directory: str = "src") -> List[str]:
    """C++ files under `directory` tracked by git, relative to root."""
    output = subprocess.run(
        ["git", "ls-files", "--", directory], cwd=root, check=True, capture_output=True, text=True
    ).stdout
    return sorted(path for path in output.splitlines() if path.endswith(SOURCE_SUFFIXES))


def count_loc(root: Path, files: Iterable[str]) -> Dict[str, int]:
    """Code lines per layer of `files` (paths relative to root)."""
    per_layer: Counter = Counter()
    for path in files:
        per_layer[layer_of(path)] += code_lines((root / path).read_text(encoding="utf-8", errors="replace"))
    return dict(sorted(per_layer.items()))


def _per_kloc(count: int, loc: int) -> float:
    return round(count * 1000 / loc, 2) if loc else 0.0


def build_metrics(findings: List[Finding], loc: Dict[str, int], meta: dict) -> dict:
    """Everything summary.md shows, as JSON-ready data. `meta` holds date, commit, tools, config."""
    total_loc = sum(loc.values())
    by_layer = Counter(f.layer for f in findings)
    return {
        "schema": SCHEMA,
        **meta,
        "loc": {"total": total_loc, "by_layer": loc},
        "findings": {
            "total": len(findings),
            "per_kloc": _per_kloc(len(findings), total_loc),
            "by_tool": dict(sorted(Counter(f.tool for f in findings).items())),
            "by_severity": dict(sorted(Counter(f"{f.tool}:{f.severity}" for f in findings).items())),
            "by_check": dict(Counter(f"{f.tool}:{f.check}" for f in findings).most_common()),
            "by_category": dict(Counter(category(f) for f in findings).most_common()),
            "by_layer": {
                layer: {"count": by_layer.get(layer, 0), "per_kloc": _per_kloc(by_layer.get(layer, 0), lines)}
                for layer, lines in loc.items()
            },
        },
        # a function both too complex and too long is one function
        "complex_functions": len({(f.file, f.line) for f in findings if f.check in COMPLEXITY_CHECKS}),
    }


def category(finding: Finding) -> str:
    """'bugprone', 'performance'... for clang-tidy; the severity ('style', 'warning'...) for cppcheck."""
    if finding.tool == "clang-tidy":
        return finding.check.split("-", 1)[0]
    return f"cppcheck {finding.severity}"


def compare(old_metrics: dict, old_findings: List[dict], new_metrics: dict, new_findings: List[Finding]) -> dict:
    """What changed between two reports: totals, per check, findings fixed and introduced,
    and whether the setup (tools, configuration) differs, which makes the numbers not comparable as is."""
    old_keys = Counter(Finding(**f).key for f in old_findings)
    new_keys = Counter(f.key for f in new_findings)
    old_checks = Counter(old_metrics["findings"]["by_check"])
    new_checks = Counter(new_metrics["findings"]["by_check"])
    checks = sorted(set(old_checks) | set(new_checks))
    setup_changes = [
        name
        for name in ("tools", "config_hash")
        if old_metrics.get(name) != new_metrics.get(name)
    ]
    return {
        "against": {"date": old_metrics.get("date"), "commit": old_metrics.get("git", {}).get("commit")},
        "setup_changes": setup_changes,
        "loc": (old_metrics["loc"]["total"], new_metrics["loc"]["total"]),
        "total": (old_metrics["findings"]["total"], new_metrics["findings"]["total"]),
        "per_kloc": (old_metrics["findings"]["per_kloc"], new_metrics["findings"]["per_kloc"]),
        "complex_functions": (old_metrics.get("complex_functions", 0), new_metrics.get("complex_functions", 0)),
        "fixed": sum((old_keys - new_keys).values()),
        "introduced": sum((new_keys - old_keys).values()),
        "by_check": {
            check: (old_checks.get(check, 0), new_checks.get(check, 0))
            for check in checks
            if old_checks.get(check, 0) != new_checks.get(check, 0)
        },
    }


def load_findings(path: Path) -> Optional[List[dict]]:
    return json.loads(path.read_text(encoding="utf-8")) if path.exists() else None
