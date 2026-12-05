import unittest

from quality.debt import form_fields, parse_issue, render_debt_log, same_except_date

BODY = """### Area

ui

### Impact

High

### Estimate

M

### Origin

performance measurement

### Description

Display blocks the UI thread.

### Proposed fix

_No response_"""


def issue(**overrides):
    values = dict(
        number=12,
        title="Debt: display freezes the UI",
        url="https://github.com/o/r/issues/12",
        state="OPEN",
        createdAt="2026-12-04T10:00:00Z",
        closedAt=None,
        body=BODY,
    )
    values.update(overrides)
    values["url"] = f"https://github.com/o/r/issues/{values['number']}"
    return values


class DebtTest(unittest.TestCase):
    def test_form_fields(self):
        fields = form_fields(BODY)
        self.assertEqual(fields["Impact"], "High")
        self.assertEqual(fields["Proposed fix"], "")

    def test_template_hints_are_ignored(self):
        body = "<!-- intro -->\n\n### Area\n\n<!-- One of: app, ui -->\nui\n\n### Impact\n\n<!-- High,\nMedium -->\n\n### Estimate\n\nS\n"
        fields = form_fields(body)
        self.assertEqual((fields["Area"], fields["Impact"], fields["Estimate"]), ("ui", "", "S"))
        self.assertEqual(parse_issue(issue(body=body)).impact, "?")

    def test_parse_issue(self):
        item = parse_issue(issue())
        self.assertEqual((item.title, item.area, item.impact, item.estimate, item.opened, item.open), ("display freezes the UI", "ui", "High", "M", "2026-12-04", True))

    def test_issue_without_form_fields_gets_question_marks(self):
        item = parse_issue(issue(body="free text", title="Something old"))
        self.assertEqual((item.title, item.area, item.impact, item.estimate, item.origin), ("Something old", "?", "?", "?", "?"))

    def test_render_totals_open_and_closed(self):
        items = [
            parse_issue(issue()),
            parse_issue(issue(number=13, body=BODY.replace("High", "Low").replace("\nM\n", "\nS\n"))),
            parse_issue(issue(number=14, state="CLOSED", closedAt="2026-12-20T00:00:00Z")),
        ]
        text = render_debt_log(items, "2026-12-21")
        self.assertIn("| Open | 2 | 2.5 |", text)
        self.assertIn("| Open, impact High | 1 | 2 |", text)
        self.assertIn("| Paid back (closed) | 1 | 2 |", text)
        self.assertIn("| [#14](https://github.com/o/r/issues/14) | display freezes the UI | ui | High | M | performance measurement | 2026-12-04 | 2026-12-20 |", text)

    def test_render_empty(self):
        text = render_debt_log([], "2026-12-04")
        self.assertIn("| Open | 0 | 0 |", text)
        self.assertIn("None yet.", text)

    def test_same_except_date_ignores_generated_line(self):
        items = [parse_issue(issue())]
        self.assertTrue(same_except_date(render_debt_log(items, "2026-12-04"), render_debt_log(items, "2026-12-05")))

    def test_same_except_date_sees_real_change(self):
        before = render_debt_log([parse_issue(issue())], "2026-12-04")
        after = render_debt_log([parse_issue(issue(state="CLOSED", closedAt="2026-12-05T00:00:00Z"))], "2026-12-05")
        self.assertFalse(same_except_date(before, after))


if __name__ == "__main__":
    unittest.main()
