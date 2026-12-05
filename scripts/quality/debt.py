"""The debt log: GitHub issues labelled tech-debt (template .github/ISSUE_TEMPLATE/tech_debt.md)."""

from __future__ import annotations

import re
from collections import Counter
from dataclasses import dataclass
from typing import Dict, List, Optional

LABEL = "tech-debt"
IMPACTS = ("High", "Medium", "Low")
# Days of work per estimate, for the totals: S is under half a day, M up to 2 days, L more
# than 2 days (counted as 5).
ESTIMATE_DAYS = {"S": 0.5, "M": 2.0, "L": 5.0}

_HEADING = re.compile(r"^###\s+(.+?)\s*$")
_COMMENT = re.compile(r"<!--.*?-->", re.DOTALL)


@dataclass(frozen=True)
class DebtItem:
    number: int
    title: str
    url: str
    open: bool
    opened: str  # YYYY-MM-DD
    closed: Optional[str]
    area: str
    impact: str
    estimate: str
    origin: str


def form_fields(body: str) -> Dict[str, str]:
    """The '### Label' sections of an issue body, as label -> text. The template's <!-- hints -->
    and GitHub's '_No response_' are dropped."""
    fields: Dict[str, List[str]] = {}
    current = None
    for line in _COMMENT.sub("", body or "").splitlines():
        heading = _HEADING.match(line)
        if heading:
            current = heading.group(1)
            fields[current] = []
        elif current is not None:
            fields[current].append(line)
    cleaned = {}
    for label, lines in fields.items():
        text = "\n".join(lines).strip()
        cleaned[label] = "" if text == "_No response_" else text
    return cleaned


def parse_issue(issue: dict) -> DebtItem:
    """One issue of `gh issue list --json number,title,url,state,createdAt,closedAt,body`."""
    fields = form_fields(issue.get("body", ""))
    title = re.sub(r"^Debt:\s*", "", issue["title"]).strip()
    return DebtItem(
        number=issue["number"],
        title=title,
        url=issue["url"],
        open=issue["state"].upper() == "OPEN",
        opened=issue["createdAt"][:10],
        closed=(issue.get("closedAt") or "")[:10] or None,
        area=fields.get("Area", "") or "?",
        impact=fields.get("Impact", "") if fields.get("Impact") in IMPACTS else "?",
        estimate=fields.get("Estimate", "") if fields.get("Estimate") in ESTIMATE_DAYS else "?",
        origin=fields.get("Origin", "").replace("\n", " ") or "?",
    )


def _days(items: List[DebtItem]) -> str:
    total = sum(ESTIMATE_DAYS.get(item.estimate, 0.0) for item in items)
    return f"{total:g}"


def _row(item: DebtItem, with_closed: bool) -> str:
    cells = [
        f"[#{item.number}]({item.url})",
        item.title.replace("|", "\\|"),
        item.area,
        item.impact,
        item.estimate,
        item.origin.replace("|", "\\|"),
        item.opened,
    ]
    if with_closed:
        cells.append(item.closed or "")
    return "| " + " | ".join(cells) + " |"


def same_except_date(old: str, new: str) -> bool:
    """True when two rendered logs differ at most in their "Generated on" line, so a run that
    only moves the date need not rewrite the file."""

    def body(text: str) -> List[str]:
        return [line for line in text.splitlines() if not line.startswith("Generated on ")]

    return body(old) == body(new)


def render_debt_log(items: List[DebtItem], generated: str) -> str:
    impact_order = {impact: index for index, impact in enumerate(IMPACTS)}
    open_items = sorted((i for i in items if i.open), key=lambda i: (impact_order.get(i.impact, 9), i.number))
    closed_items = sorted((i for i in items if not i.open), key=lambda i: (i.closed or "", i.number), reverse=True)
    by_impact = Counter(i.impact for i in open_items)

    out = [
        "# Debt log",
        "",
        f"Generated on {generated} by `python3 scripts/debt-log.py` from the GitHub issues labelled "
        f"[`{LABEL}`](https://github.com/Splinter3D/Splinter3D/issues?q=label%3A{LABEL}). "
        "Do not edit by hand: change the issues and run the script again.",
        "",
        "## Summary",
        "",
        "| | Items | Estimated effort (days) |",
        "| --- | --- | --- |",
        f"| Open | {len(open_items)} | {_days(open_items)} |",
    ]
    out += [f"| Open, impact {impact} | {by_impact.get(impact, 0)} | {_days([i for i in open_items if i.impact == impact])} |" for impact in IMPACTS]
    out += [
        f"| Paid back (closed) | {len(closed_items)} | {_days(closed_items)} |",
        "",
        "Effort: S = half a day, M = 2 days, L = 5 days (an L is anything over 2 days).",
        "",
        "## Open",
        "",
    ]
    header = "| Issue | Debt | Area | Impact | Estimate | Origin | Opened |"
    if open_items:
        out += [header, "| --- | --- | --- | --- | --- | --- | --- |"] + [_row(i, False) for i in open_items]
    else:
        out.append("None.")
    out += ["", "## Paid back", ""]
    if closed_items:
        out += [header + " Closed |", "| --- | --- | --- | --- | --- | --- | --- | --- |"] + [_row(i, True) for i in closed_items]
    else:
        out.append("None yet.")
    out.append("")
    return "\n".join(out)
