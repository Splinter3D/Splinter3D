"""Builds the architecture diagram (Excalidraw JSON) from the code.

Two parts: the layer graph (one box per src/ layer and per external library in use, one
arrow per layer -> target pair found in the #includes, forbidden ones dashed red) and the
folder tree (repository top-level folders one level deep, src/ fully, files grouped by
stem, notes from the layer READMEs). Output is deterministic: ids, seeds and indices come
from element paths and order, never from the clock.
"""

import datetime
import hashlib
import re
import subprocess
from pathlib import Path
from typing import Dict, List, Optional, Tuple

from .scan import scan, violations

GREEN, YELLOW, RED, WHITE = "#b2f2bb", "#ffec99", "#ffc9c9", "#ffffff"
INK, FORBIDDEN = "#1e1e1e", "#e03131"
FOLDER_SIZE, NOTE_SIZE = 22, 15
SKIPPED_FILES = {"README.md", ".gitkeep"}

LAYER_SLOTS = {
    "app": (2500, 110),
    "ui": (1800, 360),
    "application": (2500, 360),
    "rendering": (3800, 360),
    "core": (1880, 630),
    "platform": (2500, 630),
    "geometry": (3200, 630),
}
LAYER_BOX = (280, 80)
EXTERNAL_Y, EXTERNAL_BOX, EXTERNAL_GAP = 930, (300, 80), 40
EXTERNAL_SLOTS = {"wxWidgets": 1500, "nlohmann-json": 2500, "curl": 2840, "OpenCASCADE": 3180}
TREE_TOP, ROW_GAP = 1300, 10
COLUMNS = [0, 272, 565, 1185, 1679, 2299, 2919, 3539, 4159]
NOTE_MAX = 90
_BASE62 = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"


# ---------------------------------------------------------------- README notes

_BULLET = re.compile(r"^- `([^`/]+)/` - (.*)$")


def _first_sentence(text: str) -> str:
    text = text.replace("**", "").replace("`", "")  # Excalidraw shows Markdown as-is
    depth, end = 0, len(text)
    for i, char in enumerate(text):
        depth += char in "([{"
        depth -= char in ")]}"
        if char in ".!?" and depth <= 0 and (i + 1 == len(text) or text[i + 1].isspace()):
            end = i + 1
            break
    sentence = text[:end].strip()
    if len(sentence) > NOTE_MAX:
        sentence = sentence[: NOTE_MAX - 1].rsplit(" ", 1)[0].rstrip(",;:") + "…"
    return sentence


def readme_notes(layer_dir: Path) -> Dict[str, str]:
    """Folder name -> first sentence of its bullet (`- \\`name/\\` - text`) in layer_dir/README.md."""
    readme = layer_dir / "README.md"
    if not readme.is_file():
        return {}
    notes, current, parts = {}, None, []

    def flush():
        if current is not None:
            notes[current] = _first_sentence(" ".join(parts))

    for line in readme.read_text(encoding="utf-8", errors="replace").splitlines():
        match = _BULLET.match(line)
        if match:
            flush()
            current, parts = match.group(1), [match.group(2).strip()]
        elif current is not None and line.startswith((" ", "\t")) and line.strip():
            parts.append(line.strip())
        else:
            flush()
            current, parts = None, []
    flush()
    return notes


# ---------------------------------------------------------------- elements


def _text_size(text: str, size: float) -> Tuple[float, float]:
    lines = text.split("\n")
    return round(max(len(line) for line in lines) * size * 0.56, 2), round(len(lines) * size * 1.25, 2)


class _Doc:
    def __init__(self):
        self.elements: List[dict] = []
        self.by_id: Dict[str, dict] = {}

    def _base(self, key: str, kind: str, x: float, y: float, w: float, h: float, data: Optional[dict]) -> dict:
        digest = hashlib.sha1(key.encode("utf-8")).hexdigest()
        element = {
            "id": "s3d-" + digest[:12],
            "type": kind,
            "x": round(x, 2),
            "y": round(y, 2),
            "width": round(w, 2),
            "height": round(h, 2),
            "angle": 0,
            "strokeColor": INK,
            "backgroundColor": "transparent",
            "fillStyle": "solid",
            "strokeWidth": 2,
            "strokeStyle": "solid",
            "roughness": 0,
            "opacity": 100,
            "groupIds": [],
            "frameId": None,
            "index": None,
            "roundness": None,
            "seed": int(digest[12:20], 16) % 2**31,
            "version": 1,
            "versionNonce": int(digest[20:28], 16) % 2**31,
            "isDeleted": False,
            "boundElements": [],
            "updated": 0,
            "link": None,
            "locked": False,
        }
        if data is not None:
            element["customData"] = data
        if element["id"] in self.by_id:
            raise ValueError(f"duplicate element key: {key}")
        self.elements.append(element)
        self.by_id[element["id"]] = element
        return element

    def text(self, key, x, y, text, size, color=INK, container=None, data=None) -> dict:
        w, h = _text_size(text, size)
        element = self._base("text:" + key, "text", x, y, w, h, data)
        element.update(
            {
                "strokeColor": color,
                "text": text,
                "originalText": text,
                "fontSize": size,
                "fontFamily": 6,
                "textAlign": "center" if container else "left",
                "verticalAlign": "middle" if container else "top",
                "containerId": container["id"] if container else None,
                "autoResize": True,
                "lineHeight": 1.25,
            }
        )
        if container:
            element["x"] = round(container["x"] + (container["width"] - w) / 2, 2)
            element["y"] = round(container["y"] + (container["height"] - h) / 2, 2)
            container["boundElements"].append({"type": "text", "id": element["id"]})
        return element

    def box(self, key, x, y, w, h, label, size, fill, rounded, data=None, stroke=INK) -> dict:
        element = self._base("box:" + key, "rectangle", x, y, w, h, data)
        element.update({"backgroundColor": fill, "roundness": {"type": 3} if rounded else None, "strokeColor": stroke})
        self.text(key, 0, 0, label, size, container=element)
        return element

    def move(self, box: dict, y: float):
        dy = y - box["y"]
        box["y"] = round(y, 2)
        for bound in box["boundElements"]:
            if bound["type"] == "text":
                self.by_id[bound["id"]]["y"] = round(self.by_id[bound["id"]]["y"] + dy, 2)

    def arrow(self, key, start, end, start_point, end_point, color=INK, dashed=False, data=None) -> dict:
        element = self._base("arrow:" + key, "arrow", 0, 0, 0, 0, data)
        element.update(
            {
                "strokeColor": color,
                "strokeStyle": "dashed" if dashed else "solid",
                "roundness": {"type": 2},
                "startBinding": {"elementId": start["id"], "mode": "inside", "fixedPoint": list(start_point)},
                "endBinding": {"elementId": end["id"], "mode": "inside", "fixedPoint": list(end_point)},
                "startArrowhead": None,
                "endArrowhead": "arrow",
                "elbowed": False,
                "lastCommittedPoint": None,
            }
        )
        start["boundElements"].append({"type": "arrow", "id": element["id"]})
        end["boundElements"].append({"type": "arrow", "id": element["id"]})
        return element

    def line(self, key, x, y, w, color, dashed) -> dict:
        element = self._base("line:" + key, "line", x, y, w, 0, None)
        element.update(
            {
                "strokeColor": color,
                "strokeStyle": "dashed" if dashed else "solid",
                "points": [[0, 0], [w, 0]],
                "lastCommittedPoint": None,
                "startArrowhead": None,
                "endArrowhead": "arrow",
            }
        )
        return element

    def finish(self) -> List[dict]:
        """Lays every arrow out from its bindings and numbers the elements in order."""
        for element in self.elements:
            if element["type"] != "arrow":
                continue
            (x0, y0), (x1, y1) = (self._anchor(element[end]) for end in ("startBinding", "endBinding"))
            element.update(
                {
                    "x": round(x0, 2),
                    "y": round(y0, 2),
                    "width": round(abs(x1 - x0), 2),
                    "height": round(abs(y1 - y0), 2),
                    "points": [[0, 0], [round(x1 - x0, 2), round(y1 - y0, 2)]],
                }
            )
        if len(self.elements) > len(_BASE62) ** 2:
            raise ValueError("too many elements for two-digit fractional indices")
        for number, element in enumerate(self.elements):
            element["index"] = "b" + _BASE62[number // 62] + _BASE62[number % 62]
        return self.elements

    def _anchor(self, binding: dict) -> Tuple[float, float]:
        box = self.by_id[binding["elementId"]]
        fx, fy = binding["fixedPoint"]
        return box["x"] + fx * box["width"], box["y"] + fy * box["height"]


def _box_size(label: str, size: float = FOLDER_SIZE) -> Tuple[float, float]:
    lines = label.split("\n")
    return round(12.6 * size / 22 * max(len(line) for line in lines) + 36, 1), 40 + (len(lines) - 1) * 29.25


# ---------------------------------------------------------------- tree


class _Node:
    def __init__(self, path: str, label: str, kind: str):
        self.path, self.label, self.kind = path, label, kind
        self.children: List["_Node"] = []
        self.fill = GREEN
        self.note: Optional[str] = None
        self.box: Optional[dict] = None


def _stems(names: List[str]) -> str:
    stems = sorted({name.split(".", 1)[0] or name for name in names})
    rows = [" · ".join(stems[i : i + 3]) for i in range(0, len(stems), 3)]
    return "\n".join(rows)


def _visible(path: Path) -> bool:
    return not path.name.startswith(".") and path.name != "__pycache__"


def _src_node(folder: Path, repo: Path, bad: set, notes: Dict[str, str]) -> _Node:
    rel = folder.relative_to(repo).as_posix()
    node = _Node(rel, folder.name + "/", "folder")
    entries = sorted(folder.iterdir())
    files = [p.name for p in entries if p.is_file() and _visible(p) and p.name not in SKIPPED_FILES]
    for sub in (p for p in entries if p.is_dir() and _visible(p)):
        node.children.append(_src_node(sub, repo, bad, notes))
    if files:
        leaf = _Node(rel, _stems(files), "files")
        leaf.fill = RED if any(f"{rel}/{name}" in bad for name in files) else GREEN
        node.children.insert(0, leaf)
    parts = rel.split("/")
    if not node.children:
        node.fill = YELLOW
    if len(parts) >= 2 and any(b.startswith(rel + "/") for b in bad):
        node.fill = RED
    if len(parts) == 3:
        node.note = notes.get(f"{parts[1]}/{parts[2]}")
    return node


def _top_level_dirs(repo: Path) -> Dict[str, List[str]]:
    """Top-level folder -> its direct sub-folders: tracked ones in a git repo, else what is on disk."""
    tree: Dict[str, set] = {}
    try:
        listed = subprocess.run(
            ["git", "-C", str(repo), "ls-files"], capture_output=True, text=True, check=True
        ).stdout.splitlines()
        if not listed or Path(subprocess.run(
            ["git", "-C", str(repo), "rev-parse", "--show-toplevel"], capture_output=True, text=True, check=True
        ).stdout.strip()).resolve() != repo.resolve():
            raise RuntimeError("not the repository root")
        for path in listed:
            parts = path.split("/")
            if len(parts) >= 2:
                tree.setdefault(parts[0], set())
            if len(parts) >= 3:
                tree[parts[0]].add(parts[1])
    except (OSError, subprocess.CalledProcessError, RuntimeError):
        tree = {}
        for top in (p for p in repo.iterdir() if p.is_dir() and _visible(p)):
            tree[top.name] = {p.name for p in top.iterdir() if p.is_dir() and _visible(p)}
    return {name: sorted(subs) for name, subs in sorted(tree.items())}


def _tree(repo: Path, bad: set, rules: dict) -> _Node:
    root = _Node("", repo.resolve().name + "/", "folder")
    notes = {}
    for layer in rules["layers"]:
        for folder, note in readme_notes(repo / "src" / layer).items():
            notes[f"{layer}/{folder}"] = note
    for top, subs in _top_level_dirs(repo).items():
        if top == "src":
            continue
        node = _Node(top, top + "/", "folder")
        for sub in subs:
            child = _Node(f"{top}/{sub}", sub + "/", "folder")
            path = repo / top / sub
            if path.is_dir() and not any(p.name != ".gitkeep" for p in path.iterdir()):
                child.fill = YELLOW
            node.children.append(child)
        root.children.append(node)
    if (repo / "src").is_dir():
        root.children.append(_src_node(repo / "src", repo, bad, notes))
    return root


def _draw_tree(doc: _Doc, node: _Node, depth: int, cursor: List[float]) -> None:
    x = COLUMNS[min(depth, len(COLUMNS) - 1)] + 600 * max(0, depth - len(COLUMNS) + 1)
    w, h = _box_size(node.label)
    data = {"kind": node.kind, "path": node.path}
    node.box = doc.box(f"{node.kind}:{node.path}", x, cursor[0], w, h, node.label, FOLDER_SIZE, node.fill, node.kind == "files", data)
    if not node.children:
        cursor[0] += h + ROW_GAP
    else:
        for child in node.children:
            _draw_tree(doc, child, depth + 1, cursor)
            doc.arrow(f"tree:{node.path}>{child.kind}:{child.path}", node.box, child.box, (1, 0.5001), (0, 0.5001), data={"kind": "tree-edge", "path": f"{node.path}>{child.path}"})
        box = node.children[0].box
        assert box is not None
        top = box["y"]
        box = node.children[-1].box
        assert box is not None
        bottom = box["y"] + box["height"]
        doc.move(node.box, (top + bottom) / 2 - h / 2)
    if node.note:
        files = next((c for c in node.children if c.kind == "files"), None)
        anchor = files.box if files else (node.box if not node.children else None)
        if anchor is not None:
            nh = _text_size(node.note, NOTE_SIZE)[1]
            doc.text(f"note:{node.path}", anchor["x"] + anchor["width"] + 14, anchor["y"] + (anchor["height"] - nh) / 2, node.note, NOTE_SIZE, data={"kind": "note", "path": node.path})


# ---------------------------------------------------------------- layer graph


def _spread(count: int, index: int) -> float:
    return round((index + 1) / (count + 1), 4)


def _crosses(p0: Tuple[float, float], p1: Tuple[float, float], box: dict, margin: float = 2) -> bool:
    """Whether the segment p0-p1 goes through box (Liang-Barsky clipping on the box shrunk by margin)."""
    (x0, y0), (x1, y1) = p0, p1
    dx, dy = x1 - x0, y1 - y0
    lo, hi = 0.0, 1.0
    for p, q in (
        (-dx, x0 - (box["x"] + margin)),
        (dx, box["x"] + box["width"] - margin - x0),
        (-dy, y0 - (box["y"] + margin)),
        (dy, box["y"] + box["height"] - margin - y0),
    ):
        if p == 0:
            if q < 0:
                return False
            continue
        r = q / p
        if p < 0:
            lo = max(lo, r)
        else:
            hi = min(hi, r)
        if lo > hi:
            return False
    return True


def _label(name: str, rules: dict) -> str:
    return name + "/" if name in rules["layers"] else name


def _draw_layers(doc: _Doc, rules: dict, edges: Dict[Tuple[str, str], bool]) -> None:
    boxes = {}
    broken = {layer for (layer, _), forbidden in edges.items() if forbidden}
    for layer in rules["layers"]:
        x, y = LAYER_SLOTS.get(layer, (1500 + 340 * len(boxes), 110))
        fill = RED if layer in broken else GREEN
        boxes[layer] = doc.box(f"layer:{layer}", x, y, *LAYER_BOX, layer + "/", 28, fill, False, {"kind": "layer", "path": layer})

    # A layer allowed everything ("*", app/) would link to every box: draw only its arrows to the next row.
    rows = sorted({b["y"] for b in boxes.values()})
    candidates = {}
    for (layer, target), forbidden in edges.items():
        if not forbidden and "*" in rules["layers"][layer]:
            below = [y for y in rows if y > boxes[layer]["y"]]
            if target not in rules["layers"] or not below or boxes[target]["y"] != below[0]:
                continue
        candidates[(layer, target)] = forbidden

    externals = sorted({target for (_, target) in candidates if target not in rules["layers"]})
    wanted = []
    for name in externals:
        if name in EXTERNAL_SLOTS:
            wanted.append((EXTERNAL_SLOTS[name], name))
            continue
        users = [boxes[layer] for (layer, target) in candidates if target == name]
        wanted.append((sum(b["x"] + b["width"] / 2 for b in users) / len(users) - EXTERNAL_BOX[0] / 2, name))
    next_free = float("-inf")
    for x, name in sorted(wanted):
        x = max(x, next_free)
        boxes[name] = doc.box(f"external:{name}", x, EXTERNAL_Y, *EXTERNAL_BOX, name, 28, WHITE, False, {"kind": "external", "path": name})
        next_free = x + EXTERNAL_BOX[0] + EXTERNAL_GAP

    def side(a: dict, b: dict) -> str:
        if abs(a["y"] - b["y"]) < 1:
            return "right" if b["x"] > a["x"] else "left"
        return "bottom" if b["y"] > a["y"] else "top"

    opposite = {"right": "left", "left": "right", "bottom": "top", "top": "bottom"}

    def layout(pairs):
        ends: Dict[Tuple[str, str], List[Tuple[float, str]]] = {}
        for layer, target in pairs:
            a, b = boxes[layer], boxes[target]
            s = side(a, b)
            ends.setdefault((layer, s), []).append((b["x"] + b["y"], target))
            ends.setdefault((target, opposite[s]), []).append((a["x"] + a["y"], layer))

        def point(owner: str, other: str, where: str) -> Tuple[float, float]:
            group = sorted(ends[(owner, where)])
            t = _spread(len(group), [name for _, name in group].index(other))
            return {"bottom": (t, 1), "top": (t, 0), "right": (1, t), "left": (0, t)}[where]

        result = {}
        for layer, target in pairs:
            s = side(boxes[layer], boxes[target])
            result[(layer, target)] = (point(layer, target, s), point(target, layer, opposite[s]))
        return result

    def absolute(name: str, fixed: Tuple[float, float]) -> Tuple[float, float]:
        box = boxes[name]
        return box["x"] + fixed[0] * box["width"], box["y"] + fixed[1] * box["height"]

    # An allowed arrow that would go through another box is left out and listed instead; forbidden ones always show.
    hidden = []
    for (layer, target), (a, b) in layout(sorted(candidates)).items():
        others = [box for name, box in boxes.items() if name not in (layer, target)]
        if not candidates[(layer, target)] and any(_crosses(absolute(layer, a), absolute(target, b), o) for o in others):
            hidden.append((layer, target))
    drawn = sorted(pair for pair in candidates if pair not in hidden)

    for (layer, target), (a, b) in layout(drawn).items():
        forbidden = candidates[(layer, target)]
        doc.arrow(
            f"layer:{layer}>{target}",
            boxes[layer],
            boxes[target],
            a,
            b,
            FORBIDDEN if forbidden else INK,
            forbidden,
            {"kind": "layer-edge", "path": f"{layer}>{target}"},
        )

    notes_y = EXTERNAL_Y + EXTERNAL_BOX[1] + 30
    everything = [layer for layer, allowed in rules["layers"].items() if "*" in allowed]
    if everything:
        names = ", ".join(layer + "/" for layer in everything)
        doc.text("graph-note:everything", 1500, notes_y, f"{names} may include every layer: only its arrows to the next row are drawn.", 16)
        notes_y += 30
    if hidden:
        listed = ", ".join(f"{_label(a, rules)} → {_label(b, rules)}" for a, b in sorted(hidden))
        doc.text("graph-note:hidden", 1500, notes_y, f"Also included, not drawn (the arrow would cross a box): {listed}.", 16, data={"kind": "hidden-edges"})


# ---------------------------------------------------------------- header


def _draw_header(doc: _Doc, title: str) -> None:
    doc.text("title", 0, 0, title, 44, data={"kind": "title"})
    doc.text("source", 0, 70, "Generated by scripts/generate-architecture.py from src/ and scripts/architecture/rules.json.\nDo not edit by hand: regenerate.", 20)
    doc.text("legend", 0, 180, "Legend", 28)
    rows = [
        (GREEN, "Green: folder with code / allowed"),
        (YELLOW, "Yellow: empty folder (.gitkeep only)"),
        (RED, "Red: holds a file that breaks a dependency rule"),
    ]
    for i, (fill, label) in enumerate(rows):
        swatch = doc._base(f"swatch:{i}", "rectangle", 0, 228 + 62 * i, 70, 40, None)
        swatch["backgroundColor"] = fill
        doc.text(f"swatch:{i}", 90, 236 + 62 * i, label, 20)
    doc.text("shapes", 0, 420, "Square: folders      Rounded: files", 20)
    doc.line("forbidden", 0, 482, 70, FORBIDDEN, True)
    doc.text("forbidden", 90, 470, "Dashed red arrow: an #include rules.json forbids", 20, FORBIDDEN)
    doc.text("graph-title", 1500, 0, "Layers and real dependencies (from #include in src/)", 32)


# ---------------------------------------------------------------- entry point


def default_filename(branch: str, day: datetime.date) -> str:
    """Architecture_Splinter3D_<branch>_<DD_MM_YYYY>.excalidraw, as the hand-made diagrams were named."""
    return f"Architecture_Splinter3D_{branch.replace('/', '-')}_{day.strftime('%d_%m_%Y')}.excalidraw"


def build(repo: Path, rules: dict, title: str) -> dict:
    repo = repo.absolute()
    src = repo / "src"
    includes = scan(src, rules) if src.is_dir() else []
    found = violations(includes, src, rules)
    forbidden = {(v.include.layer, v.include.target) for v in found}
    edges = {(i.layer, i.target): (i.layer, i.target) in forbidden for i in includes}
    bad = {v.include.file.relative_to(repo).as_posix() for v in found}

    doc = _Doc()
    _draw_header(doc, title)
    _draw_layers(doc, rules, edges)
    _draw_tree(doc, _tree(repo, bad, rules), 0, [TREE_TOP])
    return {
        "type": "excalidraw",
        "version": 2,
        "source": "splinter3d-generate-architecture",
        "elements": doc.finish(),
        "appState": {"viewBackgroundColor": "#ffffff", "gridSize": 20},
        "files": {},
    }
