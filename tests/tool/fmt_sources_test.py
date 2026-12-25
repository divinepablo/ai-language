#!/usr/bin/env python3
"""Formats a copy of every Anvil source in the repository, twice.

The formatter refuses any result whose tokens or comments differ from the input, so
success means no program changed. The second pass must find nothing left to do. The
standard library itself must already be formatted.

Usage: fmt_sources_test.py --anvil <path> --root <repo> --workdir <dir>
"""

import argparse
import pathlib
import shutil
import subprocess
import sys

# Lexer inputs that deliberately do not parse.
UNPARSEABLE = {"literals.anv", "operators.anv"}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvil", required=True)
    parser.add_argument("--root", required=True)
    parser.add_argument("--workdir", required=True)
    args = parser.parse_args()
    root = pathlib.Path(args.root)
    work = pathlib.Path(args.workdir)
    shutil.rmtree(work, ignore_errors=True)

    count = 0
    for top in ("stdlib", "self-host", "tests"):
        for path in sorted((root / top).rglob("*.anv")):
            if path.name in UNPARSEABLE:
                continue
            copy = work / path.relative_to(root)
            copy.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, copy)
            count += 1

    for step in (["fmt", str(work)], ["fmt", "--check", str(work)],
                 ["fmt", "--check", str(root / "stdlib")]):
        result = subprocess.run([args.anvil, *step], capture_output=True, text=True)
        if result.returncode != 0:
            print(f"FAIL: anvil {' '.join(step)}\n{result.stdout}{result.stderr}",
                  file=sys.stderr)
            return 1
    print(f"{count} files format cleanly and stay put")
    return 0


if __name__ == "__main__":
    sys.exit(main())
