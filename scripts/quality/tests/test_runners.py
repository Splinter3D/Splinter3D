"""Tests of scripts/quality/runners.py: python3 -m unittest discover -s scripts/quality/tests -t scripts"""

import subprocess
import tempfile
import unittest
from pathlib import Path, PurePosixPath, PureWindowsPath
from unittest import mock

from quality import runners
from quality.runners import ToolError, anonymise, config_hash, run_cppcheck, suppress_under

ROOT = Path("/repo").resolve()  # C:\\repo on Windows


class CppcheckTest(unittest.TestCase):
    def run_with(self, stderr, **arguments):
        """The command run_cppcheck() runs, when cppcheck writes `stderr`."""
        result = subprocess.CompletedProcess([], 0, stdout="", stderr=stderr)
        with mock.patch.object(runners.subprocess, "run", return_value=result) as run:
            run_cppcheck("cppcheck", ROOT / "db", ROOT / "build", 2, **arguments)
        return run.call_args.args[0]

    def test_suppressed_folder(self):
        self.assertEqual(suppress_under(PurePosixPath("/repo/build")), "--suppress=*:/repo/build/*")

    def test_suppressed_folder_on_windows_has_no_drive(self):
        # cppcheck fails on "*:C:\\repo\\build/*": "\\repo\\build/*" is no line number
        self.assertEqual(suppress_under(PureWindowsPath("C:\\repo\\build")), "--suppress=*:*/repo/build/*")

    def test_only_the_sources_asked_for(self):
        everything = self.run_with("<results/>")
        self.assertIn(f"--project={ROOT / 'db' / 'compile_commands.json'}", everything)
        self.assertFalse([a for a in everything if a.startswith("--file-filter")])
        self.assertIn(f"--file-filter={ROOT / 'src'}/*", self.run_with("<results/>", source_dir=ROOT / "src"))

    def test_no_report_is_an_error(self):
        with self.assertRaisesRegex(ToolError, "invalid line number"):
            self.run_with("cppcheck: error: invalid line number")


class SetupTest(unittest.TestCase):
    def test_config_hash_ignores_how_git_checked_the_file_out(self):
        hashes = set()
        for content in (b"Checks: a\nB: c\n", b"Checks: a\r\nB: c\r\n", b"Checks: other\n"):
            with tempfile.TemporaryDirectory() as folder:
                (Path(folder) / ".clang-tidy").write_bytes(content)
                hashes.add(config_hash(Path(folder)))
        self.assertEqual(len(hashes), 2)

    def test_anonymise_removes_the_root_however_spelled(self):
        for root in (str(ROOT), ROOT.as_posix()):
            self.assertEqual(anonymise(f"{root}/src/a.cpp:1 in {root}", ROOT), "src/a.cpp:1 in .")


if __name__ == "__main__":
    unittest.main()
