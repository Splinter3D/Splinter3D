"""Tests of scripts/quality: python3 -m unittest discover -s scripts/quality/tests -t scripts"""

import unittest
from pathlib import Path

from quality.findings import Finding, dedupe, parse_clang_tidy, parse_cppcheck
from quality.metrics import build_metrics, code_lines, compare
from quality.render import render_summary

ROOT = Path("/repo").resolve()  # C:\\repo on Windows

TIDY_OUTPUT = f"""\
{ROOT}/src/ui/a.cpp:12:5: warning: use std::scoped_lock [modernize-use-scoped-lock]
   12 |     std::lock_guard<std::mutex> lock(m);
      |     ^
{ROOT}/src/geometry/b.hpp:3:7: warning: do not declare C-style arrays [cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays]
{ROOT}/src/geometry/b.hpp:3:7: warning: do not declare C-style arrays [cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays]
{ROOT}/src/ui/a.cpp:20:1: note: previous declaration is here
/usr/include/c++/v1/vector:40:1: warning: something in a system header [bugprone-foo]
{ROOT}/src/app/c.cpp:7:3: warning: an exception may be thrown in function '(lambda at {ROOT}/src/app/c.cpp:7:3)' [bugprone-exception-escape]
"""

CPPCHECK_XML = """<?xml version="1.0" encoding="UTF-8"?>
<results version="2">
    <cppcheck version="2.22.0"/>
    <errors>
        <error id="passedByValue" severity="performance" msg="Function parameter 'name' should be passed by const reference.">
            <location file="src/core/d.cpp" line="9" column="20"/>
        </error>
        <error id="toomanyconfigs" severity="information" msg="Too many configurations"/>
        <error id="normalCheckLevelMaxBranches" severity="information" msg="Limiting analysis of branches.">
            <location file="src/core/e.cpp" line="0" column="0"/>
        </error>
    </errors>
</results>
"""


def finding(**overrides):
    values = dict(tool="clang-tidy", file="src/ui/a.cpp", line=1, check="misc-x", severity="warning", message="m")
    values.update(overrides)
    return Finding(**values)


class ParseTest(unittest.TestCase):
    def test_clang_tidy_keeps_diagnostics_under_root_once_under_first_check(self):
        findings = dedupe(parse_clang_tidy(TIDY_OUTPUT, ROOT))
        self.assertEqual(
            [(f.file, f.line, f.check) for f in findings],
            [
                ("src/app/c.cpp", 7, "bugprone-exception-escape"),
                ("src/geometry/b.hpp", 3, "cppcoreguidelines-avoid-c-arrays"),
                ("src/ui/a.cpp", 12, "modernize-use-scoped-lock"),
            ],
        )

    def test_clang_tidy_message_has_no_absolute_path(self):
        message = parse_clang_tidy(TIDY_OUTPUT, ROOT)[-1].message
        self.assertNotIn(str(ROOT), message)
        self.assertIn("src/app/c.cpp:7:3", message)

    def test_clang_tidy_paths_spelled_as_the_system_does(self):
        path = ROOT / "src" / "app" / "c.cpp"
        [only] = parse_clang_tidy(f"{path}:7:3: warning: thrown in '(lambda at {path}:9:1)' [misc-x]", ROOT)
        self.assertEqual((only.file, only.line), ("src/app/c.cpp", 7))
        self.assertNotIn(str(ROOT), only.message)

    def test_clang_tidy_drive_letter_is_part_of_the_path(self):
        for path in ("C:\\repo\\src\\a.cpp", "C:/repo/src/a.cpp"):  # read on any system
            [only] = parse_clang_tidy(f"{path}:12:5: warning: m [misc-x]", ROOT)
            self.assertEqual((only.line, only.message), (12, "m"))

    def test_cppcheck_errors_without_location_are_skipped(self):
        [only] = parse_cppcheck(CPPCHECK_XML, ROOT)
        self.assertEqual((only.tool, only.file, only.line, only.check, only.severity), ("cppcheck", "src/core/d.cpp", 9, "passedByValue", "performance"))

    def test_empty_cppcheck_output(self):
        self.assertEqual(parse_cppcheck("", ROOT), [])

    def test_key_ignores_line_and_positions_in_message(self):
        a = finding(line=10, message="thrown in '(lambda at src/x.cpp:105:24)'")
        b = finding(line=42, message="thrown in '(lambda at src/x.cpp:130:2)'")
        self.assertEqual(a.key, b.key)

    def test_layer(self):
        self.assertEqual(finding(file="src/platform/t/x.cpp").layer, "platform")
        self.assertEqual(finding(file="tests/x.cpp").layer, "other")


class MetricsTest(unittest.TestCase):
    def test_code_lines_skip_blank_and_comment_lines(self):
        text = "\n".join(
            [
                "// comment",
                "/**",
                " * @brief doc",
                " */",
                "int a = 1; // trailing",
                "",
                "/* one-line */ int b;",
                "/* only */",
                "}",
            ]
        )
        self.assertEqual(code_lines(text), 3)

    def test_build_metrics_counts(self):
        findings = [
            finding(),
            finding(file="src/core/b.cpp", check="readability-function-size"),
            finding(file="src/core/b.cpp", check="readability-function-cognitive-complexity"),
            finding(tool="cppcheck", check="x", severity="style"),
        ]
        metrics = build_metrics(findings, {"ui": 1000, "core": 500}, {"date": "d"})
        f = metrics["findings"]
        self.assertEqual(f["total"], 4)
        self.assertEqual(f["per_kloc"], 2.67)
        self.assertEqual(f["by_layer"]["core"], {"count": 2, "per_kloc": 4.0})
        self.assertEqual(f["by_category"]["cppcheck style"], 1)
        self.assertEqual(metrics["complex_functions"], 1)

    def test_compare_counts_fixed_and_introduced_and_flags_setup_change(self):
        old_findings = [finding(message="a"), finding(message="b")]
        new_findings = [finding(message="b", line=99), finding(message="c")]
        old = build_metrics(old_findings, {"ui": 1000}, {"date": "d1", "git": {"commit": "x"}, "tools": {"t": "1"}, "config_hash": "h"})
        new = build_metrics(new_findings, {"ui": 1000}, {"date": "d2", "tools": {"t": "2"}, "config_hash": "h"})
        result = compare(old, [f.to_dict() for f in old_findings], new, new_findings)
        self.assertEqual((result["fixed"], result["introduced"]), (1, 1))
        self.assertEqual(result["setup_changes"], ["tools"])
        self.assertEqual(result["by_check"], {})
        self.assertEqual(result["against"], {"date": "d1", "commit": "x"})


class RenderTest(unittest.TestCase):
    META = {
        "date": "2026-12-04",
        "git": {"commit": "abc", "branch": "dev", "dirty": False},
        "tools": {"clang-tidy": "1", "cppcheck": "2"},
        "config_hash": "h",
        "analysed_files": 2,
        "failed_files": [],
    }

    def test_summary_warns_when_setup_changed(self):
        findings = [finding()]
        metrics = build_metrics(findings, {"ui": 1000}, self.META)
        old = build_metrics([], {"ui": 900}, {**self.META, "date": "2026-11-01", "config_hash": "other"})
        text = render_summary(metrics, findings, compare(old, [], metrics, findings))
        self.assertIn("Not directly comparable", text)
        self.assertIn("| Findings | 0 | 1 | +1 |", text)

    def test_summary_without_comparison(self):
        findings = [finding(check="readability-function-cognitive-complexity", message="too complex")]
        text = render_summary(build_metrics(findings, {"ui": 1000}, self.META), findings, None)
        self.assertNotIn("Changes since", text)
        self.assertIn("`src/ui/a.cpp:1` | too complex", text)


if __name__ == "__main__":
    unittest.main()
