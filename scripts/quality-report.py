#!/usr/bin/env python3
"""Static analysis report of src/: clang-tidy and cppcheck on the existing compile database.

Writes docs/quality/reports/<date>/ (summary.md, metrics.json, findings.json, raw outputs).
Never builds: configure the project once (scripts/build.sh) to get build/compile_commands.json.

Usage:
    python3 scripts/quality-report.py                                   # today's report
    python3 scripts/quality-report.py --compare docs/quality/reports/2026-12-04
    python3 scripts/quality-report.py --output /tmp/report --jobs 4
"""

from __future__ import annotations

import argparse
import datetime
import json
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))

from quality.findings import dedupe, only_under, parse_clang_tidy, parse_cppcheck  # noqa: E402
from quality.metrics import build_metrics, compare, count_loc, load_findings, tracked_sources  # noqa: E402
from quality.render import render_summary  # noqa: E402
from quality.runners import (  # noqa: E402
    ToolError,
    anonymise,
    config_hash,
    database_files,
    find_tool,
    git_state,
    run_clang_tidy,
    run_cppcheck,
    tool_version,
)


def _clean_text(text: str) -> str:
    return "\n".join(line.rstrip() for line in text.splitlines()) + "\n"


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build", help="folder holding compile_commands.json")
    parser.add_argument("--output", type=Path, help="report folder (default: docs/quality/reports/<today>)")
    parser.add_argument("--compare", type=Path, help="an earlier report folder to compare with")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4, help="parallel analyser processes")
    parser.add_argument("--force", action="store_true", help="overwrite an existing report folder")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    today = datetime.date.today().isoformat()
    output = args.output or ROOT / "docs" / "quality" / "reports" / today
    if output.exists() and any(output.iterdir()) and not args.force:
        print(f"{output} already exists: pass --force to overwrite it, or --output elsewhere", file=sys.stderr)
        return 2
    previous = None
    if args.compare:
        previous_metrics = args.compare / "metrics.json"
        previous_findings = load_findings(args.compare / "findings.json")
        if not previous_metrics.exists() or previous_findings is None:
            print(f"{args.compare} is not a report folder (metrics.json, findings.json)", file=sys.stderr)
            return 2
        previous = (json.loads(previous_metrics.read_text(encoding="utf-8")), previous_findings)

    try:
        clang_tidy = find_tool("clang-tidy", "CLANG_TIDY")
        cppcheck = find_tool("cppcheck", "CPPCHECK")
        source_dir = ROOT / "src"
        units = [p for p in database_files(args.build_dir)
                 if Path(p).is_relative_to(source_dir) and not p.endswith(".rc")]  # Windows resources: not C++
        sources = tracked_sources(ROOT)
        missing = sorted(
            p for p in sources if p.endswith(".cpp") and str((ROOT / p).resolve()) not in set(units)
        )

        print(f"clang-tidy on {len(units)} translation units...", file=sys.stderr)
        tidy = run_clang_tidy(clang_tidy, args.build_dir, units, args.jobs)
        print("cppcheck...", file=sys.stderr)
        cppcheck_xml = run_cppcheck(cppcheck, args.build_dir, args.build_dir, args.jobs, source_dir)
    except ToolError as error:
        print(error, file=sys.stderr)
        return 2

    findings = dedupe(
        only_under(
            [f for f in parse_clang_tidy(tidy.output, ROOT) if f.check != "clang-diagnostic-error"]
            + parse_cppcheck(cppcheck_xml, ROOT),
            "src/",
        )
    )
    failed = sorted(anonymise(p, ROOT) for p in tidy.failed_files) + missing
    meta = {
        "date": today,
        "git": git_state(ROOT),
        "tools": {"clang-tidy": tool_version(clang_tidy), "cppcheck": tool_version(cppcheck)},
        "config_hash": config_hash(ROOT),
        "analysed_files": len(units) - len(tidy.failed_files),
        "failed_files": failed,
    }
    metrics = build_metrics(findings, count_loc(ROOT, sources), meta)
    comparison = compare(previous[0], previous[1], metrics, findings) if previous else None

    output.mkdir(parents=True, exist_ok=True)
    # Written the way the pre-commit hooks want them (no trailing spaces, JSON indented by 2),
    # so committing a report does not rewrite it.
    (output / "clang-tidy.txt").write_text(_clean_text(anonymise(tidy.output, ROOT)), encoding="utf-8")
    (output / "cppcheck.xml").write_text(_clean_text(anonymise(cppcheck_xml, ROOT)), encoding="utf-8")
    (output / "findings.json").write_text(json.dumps([f.to_dict() for f in findings], indent=2) + "\n", encoding="utf-8")
    (output / "metrics.json").write_text(json.dumps(metrics, indent=2) + "\n", encoding="utf-8")
    (output / "summary.md").write_text(render_summary(metrics, findings, comparison), encoding="utf-8")

    print(
        f"{metrics['findings']['total']} findings ({metrics['findings']['per_kloc']} per 1,000 lines) "
        f"-> {output.relative_to(ROOT) if output.is_relative_to(ROOT) else output}/summary.md",
        file=sys.stderr,
    )
    if failed:
        print(f"warning: not analysed: {', '.join(failed)}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
