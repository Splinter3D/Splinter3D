"""Findings of the static analysers, parsed into one shape.

A finding is identified by its key (tool, file, check, message), without the line: the same
finding moved by an unrelated edit is still the same finding when two reports are compared.
"""

from __future__ import annotations

import os
import re
import xml.etree.ElementTree as ElementTree
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Iterable, List, Optional, Pattern, Tuple

# file:line:column inside a message, e.g. '(lambda at src/x.cpp:105:24)'
_POSITION_IN_MESSAGE = re.compile(r":\d+(?::\d+)?")
# /abs/path/file.cpp:12:5: warning: message [check-a,check-b]; on Windows, C:\abs\path\file.cpp:12:5...
_CLANG_TIDY_LINE = re.compile(
    r"^(?P<file>(?:[A-Za-z]:(?=[\\/]))?[^\s:][^:]*):(?P<line>\d+):(?P<column>\d+): "
    r"(?P<severity>warning|error): (?P<message>.*) \[(?P<checks>[A-Za-z0-9.,_-]+)\]$"
)


def layer_of(path: str) -> str:
    """First folder under src/ of a repository-relative path ('ui', 'geometry'...), or 'other'."""
    parts = path.split("/")
    return parts[1] if len(parts) > 2 and parts[0] == "src" else "other"


@dataclass(frozen=True)
class Finding:
    tool: str
    file: str  # relative to the repository root, '/' separators
    line: int
    check: str
    severity: str
    message: str

    @property
    def key(self) -> Tuple[str, str, str, str]:
        """Identity across reports: no line, including line numbers quoted in the message."""
        return (self.tool, self.file, self.check, _POSITION_IN_MESSAGE.sub("", self.message))

    @property
    def layer(self) -> str:
        return layer_of(self.file)

    def to_dict(self) -> dict:
        return asdict(self)


def path_pattern(path: Path, followed_by: str = "") -> Pattern[str]:
    """Finds `path`, then the expression `followed_by`, in what a tool wrote: on Windows a path
    comes with either separator, sometimes doubled (escaped), and in any case."""
    spelled = re.escape(path.as_posix()).replace("/", r"[\\/]+")
    return re.compile(spelled + followed_by, re.IGNORECASE if os.name == "nt" else 0)


def relative_path(path: str, root: Path) -> Optional[str]:
    """`path` relative to `root` with '/' separators, or None when it is outside."""
    candidate = Path(path)
    if not candidate.is_absolute():
        candidate = root / candidate
    try:
        return candidate.resolve().relative_to(root.resolve()).as_posix()
    except ValueError:
        return None


def parse_clang_tidy(text: str, root: Path) -> List[Finding]:
    """Diagnostic lines of clang-tidy output; notes, code excerpts and files outside root are skipped.

    A diagnostic raised by aliased checks ('[a,b]') is kept once, under its first check.
    """
    findings = []
    root_folder = path_pattern(root.resolve(), r"[\\/]")
    for line in text.splitlines():
        match = _CLANG_TIDY_LINE.match(line.rstrip())
        if not match:
            continue
        file = relative_path(match["file"], root)
        if file is None:
            continue
        findings.append(
            Finding(
                tool="clang-tidy",
                file=file,
                line=int(match["line"]),
                check=match["checks"].split(",")[0],
                severity=match["severity"],
                message=root_folder.sub("", match["message"]),
            )
        )
    return findings


def parse_cppcheck(xml_text: str, root: Path) -> List[Finding]:
    """Errors of a cppcheck --xml (version 2) report, at their first location under root.
    Severity "information" is about the analysis, not the code (a missing include, branches
    not followed: older versions report normalCheckLevelMaxBranches per file): skipped."""
    if not xml_text.strip():
        return []
    findings = []
    for error in ElementTree.fromstring(xml_text).iter("error"):
        location = error.find("location")
        if location is None or error.get("severity") == "information":
            continue
        file = relative_path(location.get("file", ""), root)
        if file is None:
            continue
        findings.append(
            Finding(
                tool="cppcheck",
                file=file,
                line=int(location.get("line", "0")),
                check=error.get("id", "unknown"),
                severity=error.get("severity", "unknown"),
                message=error.get("msg", ""),
            )
        )
    return findings


def dedupe(findings: Iterable[Finding]) -> List[Finding]:
    """One finding per (tool, file, line, check, message): a header is reported by every
    translation unit that includes it. Sorted by file, line, check."""
    unique = {(f.tool, f.file, f.line, f.check, f.message): f for f in findings}
    return sorted(unique.values(), key=lambda f: (f.file, f.line, f.tool, f.check, f.message))


def only_under(findings: Iterable[Finding], prefix: str) -> List[Finding]:
    """The findings whose file starts with `prefix` (e.g. 'src/')."""
    return [f for f in findings if f.file.startswith(prefix)]
