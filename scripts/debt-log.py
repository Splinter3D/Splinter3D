#!/usr/bin/env python3
"""Writes docs/quality/DEBT.md from the GitHub issues labelled tech-debt (open and closed).

Needs the GitHub CLI (gh), logged in. Usage:
    python3 scripts/debt-log.py                 # write docs/quality/DEBT.md
    python3 scripts/debt-log.py --output -      # print it instead

The file is left untouched when only its "Generated on" date would change.
"""

from __future__ import annotations

import argparse
import datetime
import json
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))

from quality.debt import LABEL, parse_issue, render_debt_log, same_except_date  # noqa: E402

FIELDS = "number,title,url,state,createdAt,closedAt,body"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", default=str(ROOT / "docs" / "quality" / "DEBT.md"), help="file to write, or - for stdout")
    args = parser.parse_args()

    if shutil.which("gh") is None:
        print("the GitHub CLI (gh) is needed: https://cli.github.com, then `gh auth login`", file=sys.stderr)
        return 2
    result = subprocess.run(
        ["gh", "issue", "list", "--label", LABEL, "--state", "all", "--limit", "1000", "--json", FIELDS],
        cwd=ROOT,
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        print(f"gh issue list failed: {result.stderr.strip()}", file=sys.stderr)
        return 2

    items = [parse_issue(issue) for issue in json.loads(result.stdout or "[]")]
    text = render_debt_log(items, datetime.date.today().isoformat())
    if args.output == "-":
        sys.stdout.write(text)
    else:
        output = Path(args.output)
        if output.is_file() and same_except_date(output.read_text(encoding="utf-8"), text):
            print(f"{output} is up to date ({len(items)} debt items), left as is", file=sys.stderr)
            return 0
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(text, encoding="utf-8")
        print(f"{len(items)} debt items -> {output}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
