"""Running clang-tidy and cppcheck on the compile database, and describing the setup."""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path, PurePath
from typing import List, Optional, Sequence

from .findings import path_pattern

# Part of the configuration: changing them changes what is counted (see config_hash()).
CPPCHECK_ARGS = (
    "--enable=warning,style,performance,portability",
    "--std=c++20",
    "--inline-suppr",
    "--suppress=missingIncludeSystem",
    "--suppress=missingInclude",
    "--suppress=unmatchedSuppression",
)

# Where to look for a tool when it is not on PATH (Homebrew keeps LLVM's tools out of it).
_EXTRA_LOCATIONS = ("/opt/homebrew/opt/llvm/bin", "/usr/local/opt/llvm/bin")


class ToolError(RuntimeError):
    pass


@dataclass
class TidyRun:
    output: str
    failed_files: List[str]  # translation units clang-tidy could not compile


def _run(command: Sequence[str]) -> "subprocess.CompletedProcess[str]":
    """Runs an analyser. It quotes our sources, which are in UTF-8 whatever the system's own encoding."""
    return subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace")


def find_tool(name: str, env_var: str) -> str:
    """$env_var if set, else `name` on PATH, else in Homebrew's LLVM folder."""
    explicit = os.environ.get(env_var)
    if explicit:
        return explicit
    found = shutil.which(name)
    if found:
        return found
    for folder in _EXTRA_LOCATIONS:
        candidate = Path(folder) / name
        if candidate.exists():
            return str(candidate)
    raise ToolError(f"{name} not found: install it or set ${env_var} to its path")


def tool_version(tool: str) -> str:
    """The line of `tool --version` that names the version, e.g. 'Homebrew LLVM version 23.1.7'."""
    output = subprocess.run([tool, "--version"], capture_output=True, text=True).stdout
    for line in output.splitlines():
        if "version" in line.lower() or line.lower().startswith("cppcheck"):
            return line.strip()
    return output.strip().splitlines()[0] if output.strip() else "unknown"


def database_files(build_dir: Path) -> List[str]:
    """Absolute paths of the translation units in build_dir/compile_commands.json."""
    database = build_dir / "compile_commands.json"
    if not database.exists():
        raise ToolError(
            f"{database} not found: configure the project once (scripts/build.sh) to create it"
        )
    entries = json.loads(database.read_text(encoding="utf-8"))
    return sorted({str((Path(e["directory"]) / e["file"]).resolve()) for e in entries})


def config_hash(root: Path) -> str:
    """sha256 of .clang-tidy and the cppcheck options: two reports are comparable when it matches."""
    digest = hashlib.sha256()
    # As committed: git may have checked it out with Windows line ends.
    digest.update((root / ".clang-tidy").read_bytes().replace(b"\r\n", b"\n"))
    digest.update("\n".join(CPPCHECK_ARGS).encode())
    return digest.hexdigest()[:16]


def run_clang_tidy(clang_tidy: str, build_dir: Path, files: Sequence[str], jobs: int) -> TidyRun:
    """clang-tidy on each file (configuration from .clang-tidy), `jobs` at a time."""

    def one(path: str):
        result = _run([clang_tidy, "-p", str(build_dir), "--quiet", path])
        # clang-tidy reports a file it cannot compile as clang-diagnostic-error findings
        return path, result.stdout, "[clang-diagnostic-error]" in result.stdout

    outputs, failed = [], []
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for path, stdout, compile_failed in pool.map(one, files):
            outputs.append(stdout)
            if compile_failed:
                failed.append(path)
    return TidyRun(output="".join(outputs), failed_files=failed)


def suppress_under(folder: PurePath) -> str:
    """The cppcheck option that leaves out what it finds in the files of `folder` (absolute).

    Without the drive of a Windows path: cppcheck reads what follows the last ':' as a line number.
    """
    anywhere = "*" if folder.drive else ""
    return f"--suppress=*:{anywhere}{folder.as_posix()[len(folder.drive):]}/*"


def run_cppcheck(
    cppcheck: str, database_dir: Path, build_dir: Path, jobs: int, source_dir: Optional[Path] = None
) -> str:
    """cppcheck on the translation units of database_dir/compile_commands.json (only those of
    source_dir, if given), without what it finds in the generated files of build_dir; returns its
    XML report."""
    only = [f"--file-filter={source_dir.resolve()}/*"] if source_dir else []
    result = _run(
        [
            cppcheck,
            f"--project={database_dir / 'compile_commands.json'}",
            *only,
            suppress_under(build_dir.resolve()),
            *CPPCHECK_ARGS,
            "--xml",
            f"-j{jobs}",
            "-q",
        ]
    )
    if "<results" not in result.stderr:
        raise ToolError(f"cppcheck failed: {result.stderr.strip() or result.stdout.strip()}")
    return result.stderr


def git_state(root: Path) -> dict:
    """Current commit and whether the work tree has uncommitted changes under src/ (the
    configuration is identified by config_hash() instead)."""

    def git(*args: str) -> str:
        return subprocess.run(["git", *args], cwd=root, capture_output=True, text=True).stdout.strip()

    return {
        "commit": git("rev-parse", "--short", "HEAD"),
        "branch": git("rev-parse", "--abbrev-ref", "HEAD"),
        "dirty": bool(git("status", "--porcelain", "--", "src")),
    }


def anonymise(text: str, root: Path) -> str:
    """Raw tool output with the repository's absolute path removed (reports are committed)."""
    root = root.resolve()
    return path_pattern(root).sub(".", path_pattern(root, r"[\\/]").sub("", text))
