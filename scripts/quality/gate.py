"""Quality gate: does a change add static analysis findings to the files it touches?

The changed files are analysed twice in the same run, with the same tools and the same
configuration: as they were before the change (the base commit) and as they are now. A finding
of the new version that the old version did not have (same tool, file, check and message, line
ignored) is new debt. Comparing two runs of one setup, rather than against a committed report,
keeps the gate independent of tool versions and of how old the last report is.
"""

from __future__ import annotations

import re
from collections import Counter
from pathlib import Path
from typing import Callable, Dict, Iterable, List, Sequence, Tuple

from .findings import Finding

SOURCE_SUFFIXES = (".cpp", ".hpp", ".h")
_INCLUDE = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.MULTILINE)


def is_source(path: str) -> bool:
    """A C++ file under src/ (repository-relative path)."""
    return path.startswith("src/") and path.endswith(SOURCE_SUFFIXES)


def units_for(
    changed: Sequence[str], units: Sequence[str], read: Callable[[str], str]
) -> Tuple[Dict[str, List[str]], List[str]]:
    """Which translation units to analyse so that every changed file is seen.

    A changed .cpp is its own unit. A changed header is seen through one unit that includes it
    directly: the .cpp with the same name next to it when it does, else the first includer.

    Args:
        changed: changed files, repository-relative.
        units: the translation units of the compile database, repository-relative.
        read: returns the text of a repository-relative file.

    Returns:
        ({unit: [changed files it covers]}, [changed files no unit covers]).
    """
    selected: Dict[str, List[str]] = {}
    unseen: List[str] = []
    unit_set = set(units)
    includes: Dict[str, List[str]] = {}

    def included_by(unit: str) -> List[str]:
        if unit not in includes:
            folder = Path(unit).parent
            resolved = []
            for name in _INCLUDE.findall(read(unit)):
                resolved.append(name)  # from an include directory, e.g. "ui/framework/x.hpp"
                resolved.append((folder / name).as_posix())  # next to the unit
            includes[unit] = resolved
        return includes[unit]

    for path in changed:
        if path.endswith(".cpp"):
            if path in unit_set:
                selected.setdefault(path, []).append(path)
            else:
                unseen.append(path)  # e.g. compiled on another platform only
            continue
        twin = str(Path(path).with_suffix(".cpp").as_posix())
        candidates = ([twin] if twin in unit_set else []) + [u for u in units if u != twin]
        relative = path[len("src/"):]
        owner = next(
            (u for u in candidates if any(i in (path, relative) for i in included_by(u))), None
        )
        if owner is None:
            unseen.append(path)
        else:
            selected.setdefault(owner, []).append(path)
    return selected, unseen


def rebase_database(entries: Iterable[dict], root: Path, base_root: Path) -> List[dict]:
    """Compile database entries pointed at a copy of src/ in base_root instead of root/src.

    Only paths into src/ move: build outputs (generated headers) and third-party include
    folders stay where they are, so both versions compile with the same flags. Pass root as
    the database spells it (resolved, like CMake writes it).
    """
    old = str(root / "src") + "/"
    new = str(base_root / "src") + "/"
    rebased = []
    for entry in entries:
        copy = dict(entry)
        copy["file"] = entry["file"].replace(old, new)
        if "command" in entry:
            copy["command"] = entry["command"].replace(old, new)
        if "arguments" in entry:
            copy["arguments"] = [a.replace(old, new) for a in entry["arguments"]]
        rebased.append(copy)
    return rebased


def new_findings(before: Iterable[Finding], after: Iterable[Finding]) -> List[Finding]:
    """The findings of `after` that `before` does not have, counted per key: a second copy of
    an existing finding (the same check firing twice in a file) is new too."""
    available = Counter(f.key for f in before)
    added = []
    for finding in sorted(after, key=lambda f: (f.file, f.line, f.tool, f.check)):
        if available[finding.key] > 0:
            available[finding.key] -= 1
        else:
            added.append(finding)
    return added


def fixed_count(before: Iterable[Finding], after: Iterable[Finding]) -> int:
    """How many findings of `before` are gone in `after`."""
    return sum((Counter(f.key for f in before) - Counter(f.key for f in after)).values())


def render_gate(
    analysed: Sequence[str], added: Sequence[Finding], fixed: int, unseen: Sequence[str]
) -> str:
    """Markdown summary of a gate run (also written to the GitHub job summary)."""
    lines = ["## Static analysis gate", ""]
    if added:
        lines.append(
            f"**{len(added)} new finding{'s' if len(added) != 1 else ''}** in "
            f"{len(analysed)} changed file{'s' if len(analysed) != 1 else ''}"
            f"{f', {fixed} fixed' if fixed else ''}."
        )
        lines += ["", "| File | Check | Message |", "| --- | --- | --- |"]
        for f in added:
            message = f.message.replace("|", "\\|")
            lines.append(f"| `{f.file}:{f.line}` | `{f.tool}:{f.check}` | {message} |")
        lines += [
            "",
            "Fix them. If a finding is wrong, silence that one line and say why: "
            "`// NOLINT(check): reason` for clang-tidy, `// cppcheck-suppress check` for cppcheck. "
            "See docs/quality/README.md.",
        ]
    else:
        lines.append(
            f"No new findings in {len(analysed)} changed file{'s' if len(analysed) != 1 else ''}"
            f"{f' ({fixed} fixed)' if fixed else ''}."
        )
    if unseen:
        lines += ["", "Not analysed (in no translation unit of this platform): "
                  + ", ".join(f"`{p}`" for p in unseen)]
    return "\n".join(lines) + "\n"
