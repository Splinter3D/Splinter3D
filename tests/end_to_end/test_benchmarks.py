"""End-to-end: scripts/run-benchmarks.py on the small scenarios of benchmarks/."""

import subprocess
import sys
import unittest

from splinter3d_e2e import REPO_ROOT, binary_path


def run_benchmarks(*args: str) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, str(REPO_ROOT / "scripts" / "run-benchmarks.py"), "--bin", str(binary_path()), *args],
                          capture_output=True, text=True, encoding="utf-8", timeout=120, check=False)


class RunBenchmarks(unittest.TestCase):
    def test_compares_variants_step_by_step(self):
        run = run_benchmarks("section-small-many-parts", "--runs", "1", "--gpu", "off", "--gpu", "auto", "--markdown")

        self.assertEqual(run.returncode, 0, run.stderr)
        rows = [[cell.strip() for cell in line.strip("|").split("|")] for line in run.stdout.splitlines()]
        self.assertEqual(rows[0][:4], ["scenario", "step", "variant", "median"])
        self.assertEqual([row[:3] for row in rows[2:]], [["section-small-many-parts", step, variant]
                                                        for step in ("open", "section") for variant in ("gpu off", "gpu auto")])
        self.assertEqual(rows[2][-1], "1.00x")

    def test_an_unknown_scenario_is_an_error(self):
        run = run_benchmarks("no-such-scenario")

        self.assertEqual(run.returncode, 2)
        self.assertIn("no-such-scenario", run.stderr)


if __name__ == "__main__":
    unittest.main()
