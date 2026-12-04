"""Quality gate: does a change add static analysis findings to the files it touches?

The changed files are analysed twice in the same run, with the same tools and the same
configuration: as they were before the change (the base commit) and as they are now. A finding
of the new version that the old version did not have (same tool, file, check and message, line
ignored) is new debt. Comparing two runs of one setup, rather than against a committed report,
keeps the gate independent of tool versions and of how old the last report is.
"""

from __future__ import annotations

import posixpath
import re
from collections import Counter
from pathlib import Path
from typing import Callable, Dict, Iterable, List, Sequence, Tuple

from .findings import Finding

SOURCE_SUFFIXES = (".cpp", ".hpp", ".h")
_INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.MULTILINE)


def is_source(path: str) -> bool:
    """A C++ file under src/ (repository-relative path)."""
    return path.startswith("src/") and path.endswith(SOURCE_SUFFIXES)


def _include_graph(files: Sequence[str], read: Callable[[str], str]) -> Dict[str, List[str]]:
    """{file: [files of src/ that include it directly]}, from the #include lines ("..." and <...>):
    a name resolves next to the including file, or under src/ (on the include path)."""
    known = set(files)
    includers: Dict[str, List[str]] = {}
    for path in files:
        folder = posixpath.dirname(path)
        for name in _INCLUDE.findall(read(path)):
            for candidate in (posixpath.normpath(posixpath.join(folder, name)), "src/" + name):
                if candidate in known:
                    includers.setdefault(candidate, []).append(path)
                    break
    return includers


def units_for(
    changed: Sequence[str], units: Sequence[str], files: Sequence[str], read: Callable[[str], str]
) -> Tuple[Dict[str, List[str]], List[str]]:
    """Which translation units to analyse so that every changed file is seen.

    A changed .cpp is its own unit. A changed header is seen through the nearest unit that
    includes it, directly or through other headers: the .cpp with the same name next to it when
    it is among the nearest, else the first of them by name.

    Args:
        changed: changed files, repository-relative.
        units: the translation units of the compile database, repository-relative.
        files: every C++ file of src/, repository-relative (headers included).
        read: returns the text of a repository-relative file.

    Returns:
        ({unit: [changed files it covers]}, [changed files no unit covers]).
    """
    selected: Dict[str, List[str]] = {}
    unseen: List[str] = []
    unit_set = set(units)
    graph: Dict[str, List[str]] = {}
    graph_built = False

    for path in changed:
        if path.endswith(".cpp"):
            if path in unit_set:
                selected.setdefault(path, []).append(path)
            else:
                unseen.append(path)  # e.g. compiled on another platform only
            continue
        if not graph_built:
            graph, graph_built = _include_graph(files, read), True
        twin = posixpath.splitext(path)[0] + ".cpp"
        owner = None
        level, visited = [path], {path}
        while level and owner is None:
            parents = sorted({p for node in level for p in graph.get(node, []) if p not in visited})
            reachable = [p for p in parents if p in unit_set]
            if reachable:
                owner = twin if twin in reachable else reachable[0]
            visited.update(parents)
            level = [p for p in parents if not p.endswith(".cpp")]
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
    # root/src itself (-I<root>/src) or anything under it, but not e.g. <root>/src-extra
    old = re.compile(re.escape(str(root / "src")) + r"(?=[/\\\s\"']|$)")
    new = str(base_root / "src").replace("\\", "\\\\")
    rebased = []
    for entry in entries:
        copy = dict(entry)
        copy["file"] = old.sub(new, entry["file"])
        if "command" in entry:
            copy["command"] = old.sub(new, entry["command"])
        if "arguments" in entry:
            copy["arguments"] = [old.sub(new, a) for a in entry["arguments"]]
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
