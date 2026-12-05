#!/usr/bin/env python3
"""Fails when a change adds static analysis findings (clang-tidy, cppcheck) to the files it touches.

Each changed C++ file of src/ is analysed as it is now and as it was in the base commit, with the
same tools and configuration (.clang-tidy of the current version); a finding only the current
version has is new technical debt. Never builds: needs build/compile_commands.json (configure the
project once with scripts/build.sh).

Usage:
    python3 scripts/quality-gate.py                         # committed changes since origin/dev
    python3 scripts/quality-gate.py --base origin/main      # ...since where this branch left main
    python3 scripts/quality-gate.py src/ui/a.cpp src/ui/a.hpp --base HEAD   # pre-commit hook

Exit status: 0 no new findings (or nothing to analyse), 1 new findings or a changed file that
does not compile, 2 setup problem (missing compile database or tool; a skip without --strict).
"""

from __future__ import annotations

import argparse
import io
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path
from typing import Dict, List, Sequence, Tuple

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))

from quality.findings import Finding, dedupe, parse_clang_tidy, parse_cppcheck, relative_path  # noqa: E402
from quality.gate import fixed_count, is_source, new_findings, rebase_database, render_gate, units_for  # noqa: E402
from quality.runners import CPPCHECK_ARGS, ToolError, find_tool, run_clang_tidy  # noqa: E402


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("files", nargs="*", help="changed files (default: every file changed since --base)")
    parser.add_argument("--base", default="origin/dev", help="what the change is compared with (default: origin/dev)")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build", help="folder holding compile_commands.json")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4, help="parallel analyser processes")
    parser.add_argument("--strict", action="store_true", help="fail (exit 2) instead of skipping when a tool or the compile database is missing")
    return parser.parse_args()


def git(*args: str, binary: bool = False):
    result = subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=not binary)
    if result.returncode != 0:
        raise ToolError(f"git {' '.join(args)}: {result.stderr.strip() if not binary else result.stderr.decode().strip()}")
    return result.stdout


def base_commit(base: str, explicit_files: bool) -> str:
    """The commit to compare with: `base` itself for the pre-commit hook (files given), else where
    the current branch left it (what a pull request's diff is computed against)."""
    if explicit_files:
        return git("rev-parse", "--verify", base + "^{commit}").strip()
    return git("merge-base", base, "HEAD").strip()


def changed_files(commit: str) -> List[str]:
    return git("diff", "--name-only", "--diff-filter=ACMR", commit, "HEAD", "--", "src").split()


def extract_tree(commit: str, destination: Path) -> None:
    """src/ as it is in `commit`, under destination, with the current .clang-tidy beside it."""
    archive = git("archive", "--format=tar", commit, "--", "src", binary=True)
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        if hasattr(tarfile, "data_filter"):  # Python 3.12+ (and security backports)
            tar.extractall(destination, filter="data")
        else:
            tar.extractall(destination)  # noqa: S202 - our own repository's tree
    shutil.copy(ROOT / ".clang-tidy", destination / ".clang-tidy")


def write_database(entries: List[dict], folder: Path) -> Path:
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "compile_commands.json").write_text(json.dumps(entries), encoding="utf-8")
    return folder


def analyse(
    clang_tidy: str, cppcheck: str, database: Path, source_root: Path, units: Sequence[str], build_dir: Path, jobs: int
) -> Tuple[List[Finding], List[str]]:
    """Findings of both tools on `units` (absolute paths), relative to source_root, and the units
    clang-tidy could not compile."""
    tidy = run_clang_tidy(clang_tidy, database, units, jobs)
    result = subprocess.run(
        [cppcheck, f"--project={database / 'compile_commands.json'}", f"--suppress=*:{build_dir.resolve()}/*",
         *CPPCHECK_ARGS, "--xml", f"-j{jobs}", "-q"],
        capture_output=True, text=True,
    )
    if "<results" not in result.stderr:
        raise ToolError(f"cppcheck failed: {result.stderr.strip() or result.stdout.strip()}")
    findings = [f for f in parse_clang_tidy(tidy.output, source_root) if f.check != "clang-diagnostic-error"]
    findings += parse_cppcheck(result.stderr, source_root)
    failed = [relative_path(p, source_root) or p for p in tidy.failed_files]
    return dedupe(findings), failed


def annotate(findings: Sequence[Finding]) -> None:
    """GitHub Actions annotations: the findings show on the pull request's diff."""
    for f in findings:
        message = f"{f.tool}:{f.check}: {f.message}".replace("%", "%25").replace("\n", "%0A")
        print(f"::error file={f.file},line={f.line},title=New static analysis finding::{message}")


def skip(reason: str, strict: bool) -> int:
    print(f"quality gate: {reason}", file=sys.stderr)
    if strict:
        return 2
    print("quality gate: skipped (pass --strict to make this an error)", file=sys.stderr)
    return 0


def main() -> int:
    args = parse_args()
    try:
        commit = base_commit(args.base, bool(args.files))
        changed = [p for p in (args.files or changed_files(commit)) if is_source(p) and (ROOT / p).exists()]
    except ToolError as error:
        return skip(str(error), args.strict)
    if not changed:
        print("quality gate: no C++ change under src/", file=sys.stderr)
        return 0

    database_file = args.build_dir / "compile_commands.json"
    if not database_file.exists():
        return skip(f"{database_file} not found: configure the project once (scripts/build.sh)", args.strict)
    try:
        clang_tidy = find_tool("clang-tidy", "CLANG_TIDY")
        cppcheck = find_tool("cppcheck", "CPPCHECK")
    except ToolError as error:
        return skip(str(error), args.strict)

    entries = json.loads(database_file.read_text(encoding="utf-8"))
    by_unit: Dict[str, dict] = {}
    for entry in entries:
        relative = relative_path(str(Path(entry["directory"]) / entry["file"]), ROOT)
        if relative and relative.startswith("src/"):
            by_unit.setdefault(relative, entry)
    if not by_unit:
        return skip(f"{database_file} lists no file of this checkout (configured on another machine or "
                    "platform?): configure the project here (scripts/build.sh)", args.strict)
    sources = sorted(p.relative_to(ROOT).as_posix() for p in (ROOT / "src").rglob("*")
                     if p.is_file() and p.suffix in (".cpp", ".hpp", ".h"))
    selected, unseen = units_for(changed, sorted(by_unit), sources,
                                 lambda p: (ROOT / p).read_text(encoding="utf-8", errors="ignore"))
    covered = sorted(p for files in selected.values() for p in files)
    if not selected:
        print(f"quality gate: nothing to analyse on this platform: {', '.join(unseen)}", file=sys.stderr)
        return 0
    print(f"quality gate: {len(covered)} changed file(s) through {len(selected)} translation unit(s), "
          f"before ({commit[:7]}) and after...", file=sys.stderr)

    with tempfile.TemporaryDirectory(prefix="quality-gate-") as temporary:
        temporary_dir = Path(temporary).resolve()  # the database holds resolved paths
        base_root = temporary_dir / "base"
        try:
            extract_tree(commit, base_root)
            head_entries = [by_unit[u] for u in selected]
            head_db = write_database(head_entries, temporary_dir / "head-db")
            head_units = [str((ROOT / u).resolve()) for u in selected]
            after, head_failed = analyse(clang_tidy, cppcheck, head_db, ROOT, head_units, args.build_dir, args.jobs)

            in_base = [u for u in selected if (base_root / u).exists()]  # a new file has no "before"
            before: List[Finding] = []
            base_failed: List[str] = []
            if in_base:
                base_db = write_database(rebase_database([by_unit[u] for u in in_base], ROOT, base_root),
                                         temporary_dir / "base-db")
                base_units = [str((base_root / u).resolve()) for u in in_base]
                before, base_failed = analyse(clang_tidy, cppcheck, base_db, base_root, base_units, args.build_dir, args.jobs)
        except ToolError as error:
            print(f"quality gate: {error}", file=sys.stderr)
            return 2

    if head_failed:
        print(f"quality gate: does not compile, so it cannot be analysed: {', '.join(head_failed)}", file=sys.stderr)
        return 1
    # A unit that no longer compiles in its old version (e.g. against newer generated headers)
    # has no reliable "before": its files are left out rather than all counted as new.
    excluded = {p for unit in base_failed for p in selected.get(unit, [])}
    if excluded:
        print(f"quality gate: old version does not compile, not compared: {', '.join(sorted(excluded))}", file=sys.stderr)
    compared = [p for p in covered if p not in excluded]
    keep = set(compared)
    before = [f for f in before if f.file in keep]
    after = [f for f in after if f.file in keep]

    added = new_findings(before, after)
    summary = render_gate(compared, added, fixed_count(before, after), unseen)
    print(summary)
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as handle:
            handle.write(summary)
    if os.environ.get("GITHUB_ACTIONS") == "true":
        annotate(added)
    return 1 if added else 0


if __name__ == "__main__":
    sys.exit(main())
