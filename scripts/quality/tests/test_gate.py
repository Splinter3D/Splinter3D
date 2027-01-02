"""Tests of scripts/quality/gate.py: python3 -m unittest discover -s scripts/quality/tests -t scripts"""

import unittest
from pathlib import Path

from quality.findings import Finding
from quality.gate import fixed_count, is_source, new_findings, rebase_database, render_gate, units_for


def finding(file="src/ui/a.cpp", line=1, check="bugprone-x", message="m", tool="clang-tidy"):
    return Finding(tool=tool, file=file, line=line, check=check, severity="warning", message=message)


class NewFindingsTest(unittest.TestCase):
    def test_moved_finding_is_not_new(self):
        self.assertEqual(new_findings([finding(line=3)], [finding(line=40)]), [])

    def test_second_copy_of_a_finding_is_new(self):
        added = new_findings([finding(line=3)], [finding(line=3), finding(line=9)])
        self.assertEqual(len(added), 1)

    def test_other_message_is_new(self):
        added = new_findings([finding(message="variable 'a'")], [finding(message="variable 'b'")])
        self.assertEqual([f.message for f in added], ["variable 'b'"])

    def test_fixed_count(self):
        self.assertEqual(fixed_count([finding(), finding(check="c")], [finding()]), 1)


class UnitsForTest(unittest.TestCase):
    FILES = {
        "src/ui/a.cpp": '#include "a.hpp"\n',
        "src/ui/a.hpp": "",
        "src/ui/b.cpp": '#include "ui/shared.hpp"\n#include "a.hpp"\n',
        "src/ui/shared.hpp": "",
        "src/core/c.cpp": "#include <vector>\n#include <core/c.hpp>\n",
        "src/core/c.hpp": '#include "platform/base.hpp"\n',
        "src/platform/base.hpp": "",
        "src/x/orphan.hpp": "",
    }

    def select(self, changed):
        units = sorted(p for p in self.FILES if p.endswith(".cpp"))
        return units_for(changed, units, sorted(self.FILES), lambda p: self.FILES[p])

    def test_cpp_is_its_own_unit(self):
        self.assertEqual(self.select(["src/core/c.cpp"]), ({"src/core/c.cpp": ["src/core/c.cpp"]}, []))

    def test_header_prefers_its_twin(self):
        selected, _ = self.select(["src/ui/a.hpp"])
        self.assertEqual(selected, {"src/ui/a.cpp": ["src/ui/a.hpp"]})

    def test_header_from_include_directory(self):
        selected, _ = self.select(["src/ui/shared.hpp"])
        self.assertEqual(selected, {"src/ui/b.cpp": ["src/ui/shared.hpp"]})

    def test_angle_bracket_include(self):
        selected, _ = self.select(["src/core/c.hpp"])
        self.assertEqual(selected, {"src/core/c.cpp": ["src/core/c.hpp"]})

    def test_header_reached_through_another_header(self):
        selected, _ = self.select(["src/platform/base.hpp"])
        self.assertEqual(selected, {"src/core/c.cpp": ["src/platform/base.hpp"]})

    def test_unseen_files(self):
        self.assertEqual(self.select(["src/win/only.cpp", "src/x/orphan.hpp"]), ({}, ["src/win/only.cpp", "src/x/orphan.hpp"]))

    def test_is_source(self):
        self.assertTrue(is_source("src/ui/a.hpp"))
        self.assertFalse(is_source("tests/unit/a.cpp"))
        self.assertFalse(is_source("src/README.md"))


class RebaseDatabaseTest(unittest.TestCase):
    ROOT = Path("/repo").resolve()  # C:\\repo on Windows
    BASE = Path("/tmp/base").resolve()

    def rebase(self, **entry):
        [rebased] = rebase_database([{"directory": f"{self.ROOT}/build", **entry}], self.ROOT, self.BASE)
        return rebased

    def test_only_src_paths_move(self):
        rebased = self.rebase(
            file=f"{self.ROOT}/src/ui/a.cpp",
            command=f"c++ -I{self.ROOT}/src -I{self.ROOT}/build/generated -c {self.ROOT}/src/ui/a.cpp",
        )
        self.assertEqual(rebased["file"], f"{self.BASE / 'src'}/ui/a.cpp")
        self.assertIn(f"-I{self.ROOT}/build/generated", rebased["command"])
        self.assertIn(f"-c {self.BASE / 'src'}/ui/a.cpp", rebased["command"])
        self.assertEqual(rebased["directory"], f"{self.ROOT}/build")

    def test_include_directory_without_trailing_slash(self):
        rebased = self.rebase(
            file=f"{self.ROOT}/src/a.cpp",
            command=f"c++ -I{self.ROOT}/src -I{self.ROOT}/src-extra -isystem {self.ROOT}/src -c {self.ROOT}/src/a.cpp",
        )
        src = self.BASE / "src"
        self.assertEqual(rebased["command"], f"c++ -I{src} -I{self.ROOT}/src-extra -isystem {src} -c {src}/a.cpp")

    def test_arguments_form(self):
        rebased = self.rebase(file=f"{self.ROOT}/src/a.cpp", arguments=["c++", f"-I{self.ROOT}/src", f"{self.ROOT}/src/a.cpp"])
        src = self.BASE / "src"
        self.assertEqual(rebased["arguments"], ["c++", f"-I{src}", f"{src}/a.cpp"])

    def test_paths_spelled_as_the_system_does(self):
        # CMake writes C:\\repo\\src with one generator and C:/repo/src with another: were one left
        # in place, the gate would compare the new version with itself.
        for root in (str(self.ROOT), self.ROOT.as_posix()):
            path = str(self.ROOT / "src" / "a.cpp").replace(str(self.ROOT), root)
            self.assertEqual(Path(self.rebase(file=path)["file"]), self.BASE / "src" / "a.cpp")


class RenderGateTest(unittest.TestCase):
    def test_passing(self):
        text = render_gate(["src/ui/a.cpp"], [], 2, [])
        self.assertIn("No new findings in 1 changed file (2 fixed).", text)

    def test_failing_lists_findings_and_escapes_pipes(self):
        text = render_gate(["src/ui/a.cpp"], [finding(line=7, message="a | b")], 0, ["src/win/w.cpp"])
        self.assertIn("**1 new finding**", text)
        self.assertIn("| `src/ui/a.cpp:7` | `clang-tidy:bugprone-x` | a \\| b |", text)
        self.assertIn("`src/win/w.cpp`", text)


if __name__ == "__main__":
    unittest.main()
