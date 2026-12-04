"""Tests for scripts/check-architecture.py, run as the pre-commit hook runs it."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "check-architecture.py"


class CheckTest(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.src = Path(self._tmp.name) / "src"
        (self.src / "ui").mkdir(parents=True)

    def tearDown(self):
        self._tmp.cleanup()

    def run_check(self):
        return subprocess.run(
            [sys.executable, str(SCRIPT), "--src", str(self.src)], capture_output=True, text=True, check=False
        )

    def test_clean_tree_exits_0(self):
        (self.src / "ui" / "a.cpp").write_text('#include "application/x.hpp"\n', encoding="utf-8")
        result = self.run_check()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("architecture: OK", result.stdout)

    def test_violation_exits_1(self):
        (self.src / "ui" / "a.cpp").write_text('#pragma once\n\n#include "geometry/occt/shape.hpp"\n', encoding="utf-8")
        result = self.run_check()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        lines = result.stdout.strip().splitlines()
        self.assertIn("src/ui/a.cpp:3: ui/ -> geometry/ (not allowed)", lines)
        self.assertEqual(lines[-1], "architecture: 1 violation(s)")


if __name__ == "__main__":
    unittest.main()
