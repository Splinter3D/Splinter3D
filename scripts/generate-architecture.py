#!/usr/bin/env python3
"""Writes the architecture diagram (.excalidraw) from src/ and scripts/architecture/rules.json.

Open the output on excalidraw.com (or any Excalidraw) to view it or export a PNG.
"""

import argparse
import datetime
import json
import subprocess
import sys
from pathlib import Path
from typing import List, Optional

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from scripts.architecture.diagram import build, default_filename  # noqa: E402
from scripts.architecture.scan import DEFAULT_RULES, load_rules  # noqa: E402


def _branch() -> str:
    try:
        result = subprocess.run(
            ["git", "-C", str(REPO), "rev-parse", "--abbrev-ref", "HEAD"], capture_output=True, text=True, check=True
        )
        return result.stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument(
        "--output",
        type=Path,
        help="file to write (default: docs/architecture/Architecture_Splinter3D_<branch>_<DD_MM_YYYY>.excalidraw)",
    )
    parser.add_argument("--title", help="diagram title (default: branch and today's date)")
    args = parser.parse_args(argv)

    branch, today = _branch(), datetime.date.today()
    title = args.title or f"Splinter3D architecture of branch {branch} ({today.isoformat()})"
    output = args.output or REPO / "docs" / "architecture" / default_filename(branch, today)
    document = build(REPO, load_rules(DEFAULT_RULES), title)
    output.parent.mkdir(parents=True, exist_ok=True)
    with open(output, "w", encoding="utf-8", newline="\n") as stream:
        json.dump(document, stream, indent=2, ensure_ascii=False)
        stream.write("\n")
    print(output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
