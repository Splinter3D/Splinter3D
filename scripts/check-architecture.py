#!/usr/bin/env python3
"""Fails when a file under src/ includes something its layer may not (rules: scripts/architecture/rules.json)."""

import argparse
import sys
from pathlib import Path
from typing import List, Optional

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.architecture.scan import DEFAULT_RULES, DEFAULT_SRC, load_rules, scan, violations  # noqa: E402


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--src", type=Path, default=DEFAULT_SRC, help="source tree to check (default: src/)")
    parser.add_argument("--rules", type=Path, default=DEFAULT_RULES, help="rules file (default: %(default)s)")
    args = parser.parse_args(argv)

    src = args.src.absolute()
    rules = load_rules(args.rules)
    found = violations(scan(src, rules), src, rules)
    for violation in found:
        where = violation.include.file.relative_to(src.parent).as_posix()
        print(f"{where}:{violation.include.line}: {violation.message}")
    print(f"architecture: {len(found)} violation(s)" if found else "architecture: OK")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
