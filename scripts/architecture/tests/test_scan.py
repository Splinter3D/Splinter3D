"""Tests for the layer-rule include scanner (scripts/architecture/scan.py)."""

import tempfile
import unittest
from pathlib import Path

from scripts.architecture.scan import DEFAULT_RULES, DEFAULT_SRC, load_rules, scan, violations


class ScanTest(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.src = Path(self._tmp.name) / "src"
        self.src.mkdir()
        self.rules = load_rules(DEFAULT_RULES)

    def tearDown(self):
        self._tmp.cleanup()

    def write(self, rel, content):
        path = self.src / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content if isinstance(content, bytes) else content.encode("utf-8"))
        return path

    def run_rules(self):
        includes = scan(self.src, self.rules)
        return includes, violations(includes, self.src, self.rules)

    def test_allowed_layer_include_passes(self):
        self.write("ui/a.cpp", '#include "application/x.hpp"\n')
        includes, found = self.run_rules()
        self.assertEqual([(i.layer, i.target) for i in includes], [("ui", "application")])
        self.assertEqual(found, [])

    def test_forbidden_layer_include_fails(self):
        self.write("ui/a.cpp", '#pragma once\n\n#include "geometry/occt/shape.hpp"\n')
        _, found = self.run_rules()
        self.assertEqual(len(found), 1)
        self.assertEqual(found[0].include.line, 3)
        self.assertEqual(found[0].message, "ui/ -> geometry/ (not allowed)")

    def test_angle_bracket_layer_include_is_checked(self):
        # src/ is on the include path, so <ui/x.hpp> is a project header, not a library
        self.write("core/sub/a.cpp", "#include <ui/x.hpp>\n#include <core/own.hpp>\n")
        includes, found = self.run_rules()
        self.assertEqual([(i.line, i.target) for i in includes], [(1, "ui")])
        self.assertEqual([v.message for v in found], ["core/ -> ui/ (not allowed)"])

    def test_geometry_may_include_nothing(self):
        self.write("geometry/a.cpp", '#include "core/x.hpp"\n')
        _, found = self.run_rules()
        self.assertEqual([v.message for v in found], ["geometry/ -> core/ (not allowed)"])

    def test_relative_include_is_own_layer(self):
        self.write("platform/t/a.cpp", '#include "sample.hpp"\n#include "../u/v.hpp"\n')
        includes, _ = self.run_rules()
        self.assertEqual(includes, [])

    def test_occt_outside_allowed_fails(self):
        self.write("application/a.cpp", "#include <TopoDS_Shape.hxx>\n")
        self.write("ui/panels/p.cpp", "#include <TopoDS_Shape.hxx>\n")
        _, found = self.run_rules()
        self.assertEqual(
            [v.message for v in found],
            ["OpenCASCADE not allowed in src/application/", "OpenCASCADE not allowed in src/ui/panels/"],
        )

    def test_occt_in_viewer_passes(self):
        self.write("ui/framework/occt/v.cpp", "#include <AIS_Shape.hxx>\n")
        self.write("geometry/occt/s.cpp", "#include <TopoDS_Shape.hxx>\n")
        includes, found = self.run_rules()
        self.assertEqual([i.target for i in includes], ["OpenCASCADE", "OpenCASCADE"])
        self.assertEqual(found, [])

    def test_wx_outside_ui_and_app_fails(self):
        self.write("application/a.cpp", "#include <wx/wx.h>\n")
        _, found = self.run_rules()
        self.assertEqual([v.message for v in found], ["wxWidgets not allowed in src/application/"])

    def test_include_spelling(self):
        self.write("ui/a.cpp", '  #  include\t"geometry/x.hpp"\r\n// #include "geometry/y.hpp"\r\n')
        includes, _ = self.run_rules()
        self.assertEqual([(i.line, i.target) for i in includes], [(1, "geometry")])

    def test_non_utf8_does_not_crash(self):
        self.write("platform/a.cpp", b'#include "core/a.hpp"\n\xff\xfe\n')
        _, found = self.run_rules()
        self.assertEqual(len(found), 1)

    def test_unknown_folders_skipped(self):
        self.write("plugins/a.cpp", '#include "geometry/x.hpp"\n')
        self.write(".DS_Store", b"\x00\x01")
        includes, _ = self.run_rules()
        self.assertEqual(includes, [])

    def test_std_headers_ignored(self):
        self.write("core/a.cpp", "#include <vector>\n#include <filesystem>\n")
        includes, _ = self.run_rules()
        self.assertEqual(includes, [])

    def test_real_src_passes(self):
        found = violations(scan(DEFAULT_SRC, self.rules), DEFAULT_SRC, self.rules)
        self.assertEqual([f"{v.include.file}:{v.include.line}: {v.message}" for v in found], [])


if __name__ == "__main__":
    unittest.main()
