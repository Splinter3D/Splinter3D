"""Tests for the architecture diagram generator (scripts/architecture/diagram.py)."""

import json
import tempfile
import unittest
from pathlib import Path

import datetime

from scripts.architecture.diagram import build, default_filename, readme_notes
from scripts.architecture.scan import DEFAULT_RULES, load_rules

GREEN, YELLOW, RED = "#b2f2bb", "#ffec99", "#ffc9c9"

FILES = {
    "src/ui/README.md": "# ui\n\n- `panels/` - Panels of the window. More text here.\n",
    "src/ui/panels/a.cpp": '#include "geometry/x.hpp"\n#include "application/s.hpp"\n',
    "src/ui/panels/a.hpp": "#pragma once\n",
    "src/ui/panels/b.hpp": "#pragma once\n",
    "src/application/s.hpp": '#include "core/c.hpp"\n#include <nlohmann/json.hpp>\n',
    "src/app/main.cpp": '#include "ui/w.hpp"\n#include "core/c.hpp"\n',
    "src/core/c.hpp": "#pragma once\n",
    "src/core/events/.gitkeep": "",
    "src/geometry/x.hpp": "#include <TopoDS_Shape.hxx>\n",
    "docs/guide/readme.txt": "",
}


class DiagramTest(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.repo = Path(self._tmp.name)
        for rel, text in FILES.items():
            path = self.repo / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(text.encode("utf-8"))
        self.doc = build(self.repo, load_rules(DEFAULT_RULES), "T")
        self.elements = self.doc["elements"]
        self.by_id = {e["id"]: e for e in self.elements}

    def tearDown(self):
        self._tmp.cleanup()

    def tagged(self, kind, path=None):
        return [
            e
            for e in self.elements
            if e.get("customData", {}).get("kind") == kind and (path is None or e["customData"].get("path") == path)
        ]

    def label(self, box):
        return next(self.by_id[b["id"]]["text"] for b in box["boundElements"] if b["type"] == "text")

    def test_output_is_valid_excalidraw(self):
        self.assertEqual(self.doc["type"], "excalidraw")
        self.assertEqual(self.doc["version"], 2)
        self.assertEqual(self.doc["source"], "splinter3d-generate-architecture")
        self.assertEqual(self.doc["files"], {})
        ids = [e["id"] for e in self.elements]
        self.assertEqual(len(ids), len(set(ids)))
        indices = [e["index"] for e in self.elements]
        self.assertEqual(indices, sorted(indices))
        self.assertEqual(len(indices), len(set(indices)))

    def test_arrows_bind_existing_elements(self):
        arrows = [e for e in self.elements if e["type"] == "arrow"]
        self.assertTrue(arrows)
        for arrow in arrows:
            for end in ("startBinding", "endBinding"):
                target = self.by_id[arrow[end]["elementId"]]
                self.assertIn(arrow["id"], [b["id"] for b in target["boundElements"]])
        for text in (e for e in self.elements if e["type"] == "text" and e["containerId"]):
            self.assertIn(text["containerId"], self.by_id)

    def test_deterministic(self):
        again = build(self.repo, load_rules(DEFAULT_RULES), "T")
        self.assertEqual(json.dumps(self.doc, sort_keys=True), json.dumps(again, sort_keys=True))

    def test_layer_graph_edges(self):
        edges = {e["customData"]["path"]: e for e in self.tagged("layer-edge")}
        self.assertEqual(
            sorted(edges), ["app>ui", "application>core", "geometry>OpenCASCADE", "ui>application", "ui>geometry"]
        )
        self.assertEqual((edges["ui>geometry"]["strokeColor"], edges["ui>geometry"]["strokeStyle"]), ("#e03131", "dashed"))
        self.assertEqual((edges["ui>application"]["strokeColor"], edges["ui>application"]["strokeStyle"]), ("#1e1e1e", "solid"))

    def test_app_edges_only_to_next_row(self):
        paths = [e["customData"]["path"] for e in self.tagged("layer-edge")]
        self.assertIn("app>ui", paths)
        self.assertNotIn("app>core", paths)

    def test_crossing_edge_listed_in_note(self):
        paths = [e["customData"]["path"] for e in self.tagged("layer-edge")]
        self.assertNotIn("application>nlohmann-json", paths)
        (note,) = self.tagged("hidden-edges")
        self.assertIn("application/ → nlohmann-json", note["text"])
        self.assertNotIn("app/ → core/", note["text"])

    def test_tree_colours(self):
        colour = lambda path: self.tagged("folder", path)[0]["backgroundColor"]  # noqa: E731
        self.assertEqual(colour("src/core/events"), YELLOW)
        self.assertEqual(colour("src/ui/panels"), RED)
        self.assertEqual(colour("src/ui"), RED)
        self.assertEqual(colour("src"), GREEN)
        self.assertEqual(colour("src/core"), GREEN)
        self.assertEqual(colour("docs/guide"), GREEN)

    def test_files_grouped_by_stem(self):
        (box,) = self.tagged("files", "src/ui/panels")
        self.assertEqual(self.label(box), "a · b")
        self.assertEqual(box["roundness"], {"type": 3})
        self.assertIsNone(self.tagged("folder", "src/ui/panels")[0]["roundness"])

    def test_note_from_readme(self):
        (note,) = self.tagged("note", "src/ui/panels")
        self.assertEqual(note["text"], "Panels of the window.")

    def test_readme_note_first_sentence_and_cut(self):
        readme = self.repo / "src" / "platform" / "README.md"
        readme.parent.mkdir(parents=True)
        long = "word " * 40
        readme.write_text(
            "- `threading/` - `Dispatcher` (singleton): shares the CPU. More text.\n"
            "- `settings/` - `SettingsRegistry`: settings any class declares (`add()`: key,\n"
            "  label). Second sentence.\n"
            f"- `long/` - {long.strip()}.\n"
            "- `bold/` - Opt-in, **off by default** (`kEnabled`).\n",
            encoding="utf-8",
        )
        notes = readme_notes(readme.parent)
        self.assertEqual(notes["threading"], "Dispatcher (singleton): shares the CPU.")
        self.assertEqual(notes["settings"], "SettingsRegistry: settings any class declares (add(): key, label).")
        self.assertLessEqual(len(notes["long"]), 90)
        self.assertTrue(notes["long"].endswith("…"))
        self.assertEqual(notes["bold"], "Opt-in, off by default (kEnabled).")


class DefaultFilenameTest(unittest.TestCase):
    def test_follows_hand_made_naming(self):
        day = datetime.date(2026, 12, 4)
        self.assertEqual(default_filename("dev", day), "Architecture_Splinter3D_dev_04_12_2026.excalidraw")
        self.assertEqual(
            default_filename("feat/architecture-check", day),
            "Architecture_Splinter3D_feat-architecture-check_04_12_2026.excalidraw",
        )


if __name__ == "__main__":
    unittest.main()
