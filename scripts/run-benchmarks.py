#!/usr/bin/env python3
"""Runs the scenarios of benchmarks/ several times and compares them: on the processor, on each GPU, or on builds.

Each run is a new process with scheduler profiles of its own, so that a run neither depends on the ones before nor
changes the user's. Runs of one scenario take turns between the variants compared: what slows the machine down for a
while slows them all.

Usage:
    scripts/run-benchmarks.py                                  # every scenario whose models are there
    scripts/run-benchmarks.py section-large section-small      # these only
    scripts/run-benchmarks.py section-large --gpu off --gpu auto --gpu radeon
    scripts/run-benchmarks.py --bin old/splinter3D --bin build/bin/splinter3D
    scripts/run-benchmarks.py --markdown                       # a table to paste

--gpu takes "auto" (what the application does by itself), "off", or part of a GPU's name, which then does all it can.
"""

import argparse
import json
import os
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCENARIOS = ROOT / "benchmarks"
FAILED = 1
USAGE = 2


def default_binary() -> Path:
    return ROOT / "build" / "bin" / ("splinter3D.exe" if os.name == "nt" else "splinter3D")


def missing_models(scenario: Path) -> list:
    steps = json.loads(scenario.read_text(encoding="utf-8"))["steps"]
    models = {step["open"] for step in steps if "open" in step}
    return sorted(m for m in models if not (scenario.parent / m).is_file())


def run(binary: Path, scenario: Path, gpu: str) -> list:
    """The report's steps. Raises RuntimeError if the scenario fails."""
    with tempfile.TemporaryDirectory(prefix="splinter3d-bench-") as folder:
        report = Path(folder) / "report.json"
        environment = dict(os.environ)
        environment["SPLINTER3D_PROFILES"] = str(Path(folder) / "profiles.json")
        environment["SPLINTER3D_SETTINGS"] = str(Path(folder) / "settings.cfg")
        environment["SPLINTER3D_GPU"] = "" if gpu == "auto" else gpu
        done = subprocess.run(
            [str(binary), "--batch", str(scenario), "--report", str(report)],
            cwd=folder, env=environment, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False)
        if done.returncode != 0 or not report.is_file():
            raise RuntimeError(f"{scenario.stem} failed ({done.returncode}): {done.stderr.strip()[-500:]}")
        return json.loads(report.read_text(encoding="utf-8"))["steps"]


def by_action(steps: list) -> dict:
    """Time and processor time of the steps of each kind, added up: a scenario may repeat them."""
    totals = {}
    for step in steps:
        total = totals.setdefault(step["action"], {"time_ms": 0.0, "cpu_ms": 0.0})
        for key in total:
            total[key] += step.get(key) or 0.0
    return totals


def duration(milliseconds: float) -> str:
    return f"{milliseconds / 1000:.2f} s" if milliseconds >= 1000 else f"{milliseconds:.1f} ms"


def rows_for(scenario: Path, variants: list, runs: int) -> list:
    results = {name: [] for name, _, _ in variants}
    for turn in range(runs):
        for name, binary, gpu in variants:
            print(f"\r{scenario.stem}: run {turn + 1}/{runs}, {name}".ljust(78), end="", file=sys.stderr, flush=True)
            results[name].append(by_action(run(binary, scenario, gpu)))
    print("\r" + " " * 78 + "\r", end="", file=sys.stderr, flush=True)

    rows = []
    for action in results[variants[0][0]][0]:
        first = None
        for name, _, _ in variants:
            totals = [r[action] for r in results[name] if action in r]
            if not totals:
                continue
            times = [t["time_ms"] for t in totals]
            median = statistics.median(times)
            cores = statistics.median(t["cpu_ms"] / t["time_ms"] if t["time_ms"] > 0 else 0.0 for t in totals)
            first = median if first is None else first
            rows.append([scenario.stem, action, name, duration(median), duration(min(times)), duration(max(times)),
                         f"{cores:.1f}", f"{first / median:.2f}x" if median > 0 else "-"])
    return rows


def show(rows: list, markdown: bool) -> None:
    header = ["scenario", "step", "variant", "median", "fastest", "slowest", "cores", "speedup"]
    widths = [max(len(row[i]) for row in [header, *rows]) for i in range(len(header))]

    def line(row: list) -> str:
        return " | ".join(cell.ljust(width) for cell, width in zip(row, widths))

    if markdown:
        print(f"| {line(header)} |")
        print("|" + "|".join("-" * (width + 2) for width in widths) + "|")
        for row in rows:
            print(f"| {line(row)} |")
    else:
        print(line(header))
        print("-+-".join("-" * width for width in widths))
        for row in rows:
            print(line(row))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("scenarios", nargs="*", help="names, without .json (default: all)")
    parser.add_argument("--runs", type=int, default=3, help="of each (default: 3)")
    parser.add_argument("--gpu", action="append", metavar="GPU", help='"auto" (default), "off" or part of a name; repeat it to compare')
    parser.add_argument("--bin", action="append", type=Path, metavar="PATH", help="the application (default: build/bin); repeat it to compare")
    parser.add_argument("--markdown", action="store_true", help="print a Markdown table")
    args = parser.parse_args()

    binaries = [b.resolve() for b in args.bin or [default_binary()]]
    scenarios = [SCENARIOS / f"{name}.json" for name in args.scenarios] or sorted(SCENARIOS.glob("*.json"))
    for file, kind in [(b, "program (build it first)") for b in binaries] + [(s, "scenario") for s in scenarios]:
        if not file.is_file():
            print(f"no such {kind}: {file}", file=sys.stderr)
            return USAGE
    if args.runs < 1:
        print("--runs must be at least 1", file=sys.stderr)
        return USAGE

    variants = []
    for number, binary in enumerate(binaries, 1):
        for gpu in args.gpu or ["auto"]:
            variants.append((f"gpu {gpu}" if len(binaries) == 1 else f"build {number}, gpu {gpu}", binary, gpu))

    rows, failed = [], False
    for scenario in scenarios:
        missing = missing_models(scenario)
        if missing:
            print(f"skipping {scenario.stem}: no {', '.join(missing)} (see scripts/fetch-assets.py)", file=sys.stderr)
            continue
        try:
            rows += rows_for(scenario, variants, args.runs)
        except RuntimeError as error:
            print(f"\n{error}", file=sys.stderr)
            failed = True
    if rows:
        show(rows, args.markdown)
    return FAILED if failed else 0


if __name__ == "__main__":
    sys.exit(main())
