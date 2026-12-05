"""Reads the #includes under src/ and checks them against the layer rules (rules.json).

A file's layer is its first folder under src/. Includes ("..." or <...>, src/ is on the
include path) whose first segment is a layer name point at that layer; other quoted
includes are resolved against the including file's folder. Other angle includes are
matched against the external libraries of the rules; anything else (the standard
library, system headers) is ignored.
"""

import json
import os
import re
from dataclasses import dataclass
from pathlib import Path

DEFAULT_RULES = Path(__file__).with_name("rules.json")
DEFAULT_SRC = Path(__file__).resolve().parents[2] / "src"

SOURCE_SUFFIXES = {".hpp", ".cpp", ".h", ".inl"}
_INCLUDE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')


@dataclass(frozen=True)
class Include:
    file: Path
    line: int
    layer: str
    target: str


@dataclass(frozen=True)
class Violation:
    include: Include
    message: str


def load_rules(path: Path) -> dict:
    with open(path, encoding="utf-8") as stream:
        return json.load(stream)


def _layer_of(path: Path, src: Path, layers: dict):
    try:
        parts = path.relative_to(src).parts
    except ValueError:
        return None
    if len(parts) < 2 or parts[0] not in layers:
        return None
    return parts[0]


def _target(kind: str, name: str, file: Path, src: Path, rules: dict):
    layers = rules["layers"]
    first = name.split("/", 1)[0]
    if "/" in name and first in layers:
        return first
    if kind == '"':
        resolved = Path(os.path.normpath(file.parent / name))
        return _layer_of(resolved, src, layers)
    for external, spec in rules["externals"].items():
        if re.search(spec["match"], name):
            return external
    return None


def scan(src: Path, rules: dict) -> list[Include]:
    """Every include of a file in a known layer that points at another layer or a listed library."""
    src = Path(os.path.normpath(src.absolute()))
    found = []
    for file in sorted(src.rglob("*")):
        if file.suffix not in SOURCE_SUFFIXES or not file.is_file():
            continue
        layer = _layer_of(file, src, rules["layers"])
        if layer is None:
            continue
        text = file.read_text(encoding="utf-8", errors="replace")
        for number, line in enumerate(text.splitlines(), start=1):
            if line.lstrip().startswith("//"):
                continue
            match = _INCLUDE.match(line)
            if not match:
                continue
            target = _target(match.group(1), match.group(2), file, src, rules)
            if target is not None and target != layer:
                found.append(Include(file, number, layer, target))
    return found


def _allowed_in(file: Path, src: Path, places: list) -> bool:
    parts = file.relative_to(src).parts
    for place in places:
        prefix = tuple(place.split("/"))
        if place == "*" or parts[: len(prefix)] == prefix:
            return True
    return False


def violations(includes: list[Include], src: Path, rules: dict) -> list[Violation]:
    src = Path(os.path.normpath(src.absolute()))
    found = []
    for include in includes:
        if include.target in rules["layers"]:
            allowed = rules["layers"][include.layer]
            if "*" not in allowed and include.target not in allowed:
                found.append(Violation(include, f"{include.layer}/ -> {include.target}/ (not allowed)"))
            continue
        places = rules["externals"][include.target]["allowed_in"]
        if not _allowed_in(include.file, src, places):
            folder = include.file.parent.relative_to(src.parent).as_posix()
            found.append(Violation(include, f"{include.target} not allowed in {folder}/"))
    return found
