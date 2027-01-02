"""End-to-end: drives the real splinter3D binary through `--batch` scripts and checks
its exit code, its output, and the STL files it writes."""

import json
import math
import os
import re
import shutil
import unittest
import zipfile
import zlib
from xml.etree import ElementTree

from splinter3d_e2e import ASSETS, BatchTestCase, bounding_box, read_stl, run_app

CUBE_ASCII = str(ASSETS / "ascii" / "cube.stl")
CUBE_BINARY = str(ASSETS / "binary" / "cube.stl")
UNIT_CUBE = ((0.0, 0.0, 0.0), (1.0, 1.0, 1.0))


class ImportExport(BatchTestCase):
    def test_ascii_cube_round_trips(self):
        run = self.run_batch([{"open": CUBE_ASCII}, {"export": "out.stl"}])

        self.assertBatchOk(run)
        triangles = read_stl(self.tmp / "out.stl")
        self.assertEqual(len(triangles), 12)
        self.assertBoxAlmostEqual(bounding_box(triangles), UNIT_CUBE)

    def test_binary_cube_round_trips(self):
        run = self.run_batch([{"open": CUBE_BINARY}, {"export": "out.stl"}])

        self.assertBatchOk(run)
        self.assertEqual(len(read_stl(self.tmp / "out.stl")), 12)

    def test_larger_model_keeps_its_triangles(self):
        source = ASSETS / "binary" / "magnolia_binary.stl"
        run = self.run_batch([{"open": str(source)}, {"export": "out.stl"}])

        self.assertBatchOk(run)
        original = read_stl(source)
        exported = read_stl(self.tmp / "out.stl")
        self.assertEqual(len(exported), len(original))
        self.assertBoxAlmostEqual(bounding_box(exported), bounding_box(original), places=3)

    def test_paths_are_relative_to_the_script(self):
        shutil.copy(CUBE_ASCII, self.tmp / "model.stl")
        (self.tmp / "out").mkdir()

        run = self.run_batch([{"open": "model.stl"}, {"export": "out/model.stl"}])

        self.assertBatchOk(run)
        self.assertTrue((self.tmp / "out" / "model.stl").is_file())

    def test_non_ascii_paths(self):
        folder = self.tmp / "modèles 3D"
        folder.mkdir()
        shutil.copy(CUBE_ASCII, folder / "cube é.stl")

        run = self.run_batch([{"open": "modèles 3D/cube é.stl"}, {"export": "modèles 3D/sortie.stl"}],
                             name="scénario.json")

        self.assertBatchOk(run)
        self.assertIn("'cube é.stl'", run.stdout)
        self.assertEqual(len(read_stl(folder / "sortie.stl")), 12)

    def test_clear_empties_the_scene(self):
        run = self.run_batch([{"open": CUBE_ASCII}, {"clear": True}, {"export": "out.stl"}])

        self.assertEqual(run.returncode, 1)
        self.assertIn("no model loaded", run.stderr)
        self.assertFalse((self.tmp / "out.stl").exists())

    def test_reports_each_step(self):
        run = self.run_batch([{"open": CUBE_ASCII}, {"open": CUBE_ASCII}, {"transform": {"target": 1}}])

        self.assertBatchOk(run)
        self.assertIn("step 1/3: open", run.stdout)
        self.assertRegex(run.stdout, r"-> model 1 'cube\.stl \(2\)' in \d+\.\d{2} ms")
        self.assertIn("step 3/3: transform 1", run.stdout)
        self.assertIn("done: 3 step(s)", run.stdout)


class ExportPlacement(BatchTestCase):
    """The export contains every model, each where the viewer shows it."""

    def test_export_applies_the_transform(self):
        run = self.run_batch([
            {"open": CUBE_ASCII},
            {"transform": {"move": [10, 20, 30]}},
            {"export": "out.stl"},
        ])

        self.assertBatchOk(run)
        self.assertBoxAlmostEqual(bounding_box(read_stl(self.tmp / "out.stl")),
                                  ((10.0, 20.0, 30.0), (11.0, 21.0, 31.0)))

    def test_export_applies_rotations(self):
        run = self.run_batch([
            {"open": CUBE_ASCII},
            {"transform": {"rotate": [0, 0, 90]}},
            {"export": "out.stl"},
        ])

        self.assertBatchOk(run)
        # The unit cube turned 90 degrees around Z spans x in [-1, 0].
        self.assertBoxAlmostEqual(bounding_box(read_stl(self.tmp / "out.stl")),
                                  ((-1.0, 0.0, 0.0), (0.0, 1.0, 1.0)))

    def test_export_writes_every_model(self):
        run = self.run_batch([
            {"open": CUBE_ASCII},
            {"open": CUBE_ASCII},
            {"transform": {"target": 1, "move": [5, 0, 0]}},
            {"export": "out.stl"},
        ])

        self.assertBatchOk(run)
        triangles = read_stl(self.tmp / "out.stl")
        self.assertEqual(len(triangles), 24)
        self.assertBoxAlmostEqual(bounding_box(triangles), ((0.0, 0.0, 0.0), (6.0, 1.0, 1.0)))


class BeamTestCase(BatchTestCase):
    """Has boxes to work on, and measures what becomes of them."""

    def write_beam(self, x: float, y: float, z: float):
        """A box of that size, as beam.stl."""
        corner = [((i & 1) * x, (i >> 1 & 1) * y, (i >> 2 & 1) * z) for i in range(8)]
        faces = [(0, 2, 3, 1), (4, 5, 7, 6), (0, 1, 5, 4), (2, 6, 7, 3), (0, 4, 6, 2), (1, 3, 7, 5)]
        lines = ["solid beam"]
        for a, b, c, d in faces:
            for triangle in ((a, b, c), (a, c, d)):
                lines += ["facet normal 0 0 0", "outer loop"]
                lines += ["vertex {} {} {}".format(*corner[i]) for i in triangle]
                lines += ["endloop", "endfacet"]
        (self.tmp / "beam.stl").write_text("\n".join(lines + ["endsolid beam", ""]), encoding="ascii")

    @staticmethod
    def volume(triangles) -> float:
        return sum(a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0])
                   for a, b, c in triangles) / 6


class Sectioning(BeamTestCase):
    """`section` splits a model into parts that fit a printer, `export_parts` writes each to its file."""

    def test_a_beam_is_split_for_a_printer(self):
        self.write_beam(400, 100, 80)

        run = self.run_batch([{"open": "beam.stl"}, {"section": {"printer": "prusa-mk4s"}}, {"export_parts": "parts"}])

        self.assertBatchOk(run)
        self.assertRegex(run.stdout, r"step 2/3: section 'beam\.stl' -> 2 part\(s\), 1 cut\(s\), [2-9]\d* joint\(s\)")
        files = sorted((self.tmp / "parts").iterdir())
        self.assertEqual([file.name for file in files], ["beam part 1.stl", "beam part 2.stl"])
        total = 0.0
        for file in files:
            triangles = read_stl(file)
            low, high = bounding_box(triangles)
            self.assertAlmostEqual(low[2], 0.0, places=3)  # on the bed
            for size, room in zip((h - l for l, h in zip(low, high)), (250, 210, 220)):
                self.assertLessEqual(size, room)
            total += self.volume(triangles)
        # Pegs fill their holes but for the clearance around them.
        self.assertAlmostEqual(total / (400 * 100 * 80), 1.0, delta=0.01)

    def test_parts_can_stay_assembled(self):
        self.write_beam(400, 100, 80)

        run = self.run_batch([
            {"open": "beam.stl"},
            {"section": {"volume": [220, 220, 250], "joint": "none", "layout": "assembled"}},
            {"export": "out.stl"},
        ])

        self.assertBatchOk(run)
        self.assertBoxAlmostEqual(bounding_box(read_stl(self.tmp / "out.stl")), ((0.0, 0.0, 0.0), (400.0, 100.0, 80.0)), places=3)

    def test_a_guide_shows_how_to_put_the_parts_together(self):
        self.write_beam(400, 100, 80)

        run = self.run_batch([
            {"open": "beam.stl"},
            {"section": {"printer": "prusa-mk4s", "joint": "dowels"}},
            {"assembly_guide": "guide.pdf"},
        ])

        self.assertBatchOk(run)
        self.assertRegex(run.stdout, r"needs \d+ dowel\(s\) of 12 . 30 mm")
        data = (self.tmp / "guide.pdf").read_bytes()
        self.assertTrue(data.startswith(b"%PDF-"))
        # zlib is the reference for what the app compresses on its own.
        texts = b""
        for match in re.finditer(rb"/Length (\d+)>>\nstream\n", data):
            texts += zlib.decompress(data[match.end():match.end() + int(match.group(1))])
        for text in (b"(beam)", b"(Assembly guide)", b"(Plate 1)", b"(Put a dowel in each hole, then push together.)"):
            self.assertIn(text, texts)

    def test_unknown_printer_exits_1(self):
        run = self.run_batch([{"open": CUBE_ASCII}, {"section": {"printer": "toaster"}}])

        self.assertEqual(run.returncode, 1)
        self.assertIn('step 2/2 (section): unknown printer "toaster"', run.stderr)


class Printing(BeamTestCase):
    """`scale`, `paint` and `export_print`: from a model to files a slicer opens."""

    CORE = "{http://schemas.microsoft.com/3dmanufacturing/core/2015/02}"
    PRUSA = "{http://schemas.slic3r.org/3mf/2017/06}"

    def read_3mf(self, name):
        # zipfile and ElementTree are the references for what the app writes on its own.
        with zipfile.ZipFile(self.tmp / name) as archive:
            self.assertIsNone(archive.testzip())
            files = {entry: archive.read(entry) for entry in archive.namelist()}
        return ElementTree.fromstring(files["3D/3dmodel.model"]), files

    def test_a_model_is_scaled_to_a_size(self):
        self.write_beam(100, 20, 10)

        run = self.run_batch([{"open": "beam.stl"}, {"scale": {"width": "5 in"}}, {"export": "out.stl"}])

        self.assertBatchOk(run)
        low, high = bounding_box(read_stl(self.tmp / "out.stl"))
        for side, size in enumerate((127.0, 25.4, 12.7)):
            self.assertAlmostEqual(high[side] - low[side], size, places=3)

    def test_paint_goes_into_a_3mf_file(self):
        self.write_beam(100, 20, 10)

        run = self.run_batch([
            {"open": "beam.stl"},
            {"paint": {"colour": "#1E88E5", "reach": "face", "at": [50, 10, 10]}},
            {"paint": {"colour": "#E53935", "reach": "brush", "at": [20, 10, 10], "diameter": 8}},
            {"export_print": {"to": "beam.3mf", "printer": "prusa-mk4s", "walls": 4, "material": "PETG"}},
        ])

        self.assertBatchOk(run)
        model, files = self.read_3mf("beam.3mf")
        colours = [base.get("displaycolor") for base in model.iter(self.CORE + "base")]
        self.assertEqual(colours, ["#F9A339", "#1E88E5", "#E53935"])
        vertices = [tuple(float(v.get(axis)) for axis in "xyz") for v in model.iter(self.CORE + "vertex")]
        area = dict.fromkeys(colours, 0.0)
        for triangle in model.iter(self.CORE + "triangle"):
            a, b, c = (vertices[int(triangle.get(corner))] for corner in ("v1", "v2", "v3"))
            u, v = [q - p for p, q in zip(a, b)], [q - p for p, q in zip(a, c)]
            normal = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
            painted = triangle.get("p1")
            area[colours[int(painted or 0)]] += math.hypot(*normal) / 2
            self.assertEqual(triangle.get(self.PRUSA + "mmu_segmentation"), {None: None, "1": "8", "2": "0C"}[painted])
        self.assertAlmostEqual(area["#E53935"], math.pi * 16, delta=2.5)
        self.assertAlmostEqual(area["#1E88E5"] + area["#E53935"], 2000, delta=0.1)
        self.assertIn(b"; perimeters = 4\n", files["Metadata/Slic3r_PE.config"])
        self.assertIn(b"; bed_shape = 0x0,250x0,250x210,0x210\n", files["Metadata/Slic3r_PE.config"])

    def test_parts_are_saved_plate_by_plate(self):
        self.write_beam(900, 200, 30)

        run = self.run_batch([
            {"open": "beam.stl"},
            {"paint": {"colour": "#43A047"}},
            {"section": {"printer": "prusa-mk4s"}},
            {"export_print": {"to": "beam.3mf", "printer": "prusa-mk4s", "slicer": "bambustudio"}},
        ])

        self.assertBatchOk(run)
        plates = sorted(path.name for path in self.tmp.glob("beam*.3mf"))
        self.assertGreater(len(plates), 1)
        for name in plates:
            model, files = self.read_3mf(name)
            self.assertIn("Metadata/model_settings.config", files)
            self.assertEqual([base.get("displaycolor") for base in model.iter(self.CORE + "base")], ["#43A047"])
            vertices = [tuple(float(v.get(axis)) for axis in "xyz") for v in model.iter(self.CORE + "vertex")]
            self.assertAlmostEqual(min(z for _, _, z in vertices), 0.0, places=4)
            self.assertEqual(len(list(model.iter(self.CORE + "item"))), len(list(model.iter(self.CORE + "object"))))


class CuttingAndUniting(BeamTestCase):
    """`cut` cuts along a plane of the scene, `union` makes one model of several."""

    def test_a_beam_is_cut_where_told(self):
        self.write_beam(100, 20, 20)

        run = self.run_batch([
            {"open": "beam.stl"},
            {"cut": {"plane": {"at": [30, 0, 0], "normal": [2, 0, 0]}, "joint": "none"}},
            {"export_parts": "parts"},
        ])

        self.assertBatchOk(run)
        self.assertIn("cut 'beam.stl' -> 2 part(s)", run.stdout)
        boxes = sorted(bounding_box(read_stl(file)) for file in (self.tmp / "parts").iterdir())
        self.assertEqual(len(boxes), 2)
        sizes = sorted(round(high[0] - low[0], 3) for low, high in boxes)
        self.assertEqual(sizes, [30.0, 70.0])

    def test_a_plane_beside_the_model_exits_1(self):
        self.write_beam(100, 20, 20)

        run = self.run_batch([{"open": "beam.stl"}, {"cut": {"plane": {"at": [130, 0, 0], "normal": [1, 0, 0]}}}])

        self.assertEqual(run.returncode, 1)

    def test_two_beams_become_one(self):
        self.write_beam(100, 20, 20)

        run = self.run_batch([
            {"open": "beam.stl"},
            {"open": "beam.stl"},
            {"transform": {"target": 1, "move": [60, -40, 0], "rotate": [0, 0, 90]}},  # across the first
            {"union": {"target": [0, 1]}},
            {"export": "cross.stl"},
        ])

        self.assertBatchOk(run)
        self.assertIn("union of 2 model(s) -> 'beam union', 1 solid(s)", run.stdout)
        triangles = read_stl(self.tmp / "cross.stl")
        # What they share is counted once.
        self.assertAlmostEqual(self.volume(triangles), 2 * 100 * 20 * 20 - 20 ** 3, delta=1.0)
        self.assertBoxAlmostEqual(bounding_box(triangles), ((0.0, -40.0, 0.0), (100.0, 60.0, 20.0)), places=3)

    def test_flat_cuts_close_again(self):
        self.write_beam(100, 20, 20)

        run = self.run_batch([
            {"open": "beam.stl"},
            {"cut": {"plane": {"at": [50, 10, 10], "normal": [1, 0.3, 0.2]}, "joint": "none"}},
            {"union": {"target": "all"}},
            {"export": "whole.stl"},
        ])

        self.assertBatchOk(run)
        self.assertRegex(run.stdout, r"union of 2 model\(s\) -> '.*', 1 solid\(s\)")
        self.assertAlmostEqual(self.volume(read_stl(self.tmp / "whole.stl")), 100 * 20 * 20, delta=1.0)


class Failures(BatchTestCase):
    def test_missing_model_exits_1(self):
        run = self.run_batch([{"open": "does_not_exist.stl"}, {"export": "out.stl"}])

        self.assertEqual(run.returncode, 1)
        self.assertIn("step 1/2 (open)", run.stderr)
        self.assertFalse((self.tmp / "out.stl").exists())

    def test_invalid_step_exits_1(self):
        run = self.run_batch([{"open": CUBE_ASCII}, {"transform": {"target": 5}}])

        self.assertEqual(run.returncode, 1)
        self.assertIn("step 2/2 (transform): no such target", run.stderr)

    def test_invalid_json_exits_2(self):
        script = self.tmp / "broken.json"
        script.write_text("{ not json", encoding="utf-8")

        run = run_app("--batch", str(script))

        self.assertEqual(run.returncode, 2)
        self.assertIn("invalid JSON", run.stderr)

    def test_missing_script_exits_2(self):
        run = run_app("--batch", str(self.tmp / "nope.json"))

        self.assertEqual(run.returncode, 2)
        self.assertIn("script not found", run.stderr)

    def test_missing_script_argument_exits_2(self):
        run = run_app("--batch")

        self.assertEqual(run.returncode, 2)
        self.assertIn("usage", run.stderr)


class Report(BatchTestCase):
    """`--report out.json`: the measurements the performance CI compares between builds."""

    def run_with_report(self, steps: list[dict]):
        script = self.tmp / "script.json"
        script.write_text(json.dumps({"steps": steps}), encoding="utf-8")
        report = self.tmp / "report.json"
        run = run_app("--batch", str(script), "--report", str(report))
        return run, report

    def test_every_step_is_measured(self):
        run, report = self.run_with_report(
            [{"open": CUBE_ASCII}, {"convert": {}}, {"pick": {"rays": 10}}, {"export": "out.stl"}])

        self.assertBatchOk(run)
        data = json.loads(report.read_text(encoding="utf-8"))
        self.assertEqual(data["format"], 1)
        self.assertTrue(data["ok"])
        self.assertEqual([step["action"] for step in data["steps"]], ["open", "convert", "pick", "export"])
        for step in data["steps"]:
            self.assertGreaterEqual(step["time_ms"], 0.0)

    def test_a_failed_run_still_writes_its_report(self):
        run, report = self.run_with_report([{"open": CUBE_ASCII}, {"open": "missing.stl"}])

        self.assertEqual(run.returncode, 1)
        data = json.loads(report.read_text(encoding="utf-8"))
        self.assertFalse(data["ok"])
        self.assertTrue(data["error"].startswith("step 2/2 (open): "))
        self.assertEqual(len(data["steps"]), 1)

    def test_report_needs_a_path(self):
        script = self.tmp / "script.json"
        script.write_text(json.dumps({"steps": []}), encoding="utf-8")

        self.assertEqual(run_app("--batch", str(script), "--report").returncode, 2)


class Headless(BatchTestCase):
    def test_batch_mode_needs_no_display(self):
        # Batch mode runs before wxWidgets starts, so it must work on a server or CI
        # runner with no X display (on Linux, the GUI would refuse to start).
        env = {key: value for key, value in os.environ.items() if key not in ("DISPLAY", "WAYLAND_DISPLAY")}

        run = self.run_batch([{"open": CUBE_ASCII}, {"export": "out.stl"}], env=env)

        self.assertBatchOk(run)


if __name__ == "__main__":
    unittest.main()
