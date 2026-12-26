#!/usr/bin/env python3
"""Runs one of the Anvil unit tests of the self-hosted compiler with `anvil test`.

The tests import the compiler's modules from self-host/ and call them directly. The
compiler that builds them is Stage 1 itself, so none of this involves Stage 0's front
end. `anvil test` builds next to the sources; they are copied so that this happens in
the work directory.

Usage: unit_test.py --anvil <path> --root <repo> --platform <dir> --workdir <dir> <name>
"""

import argparse
import os
import pathlib
import re
import shutil
import subprocess
import sys


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvil", required=True)
    parser.add_argument("--root", required=True)
    parser.add_argument("--platform", required=True)
    parser.add_argument("--workdir", required=True)
    parser.add_argument("name", help="lexer_test, for example")
    args = parser.parse_args()

    root = pathlib.Path(args.root).resolve()
    work = pathlib.Path(args.workdir).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    for name in ("support.anv", f"{args.name}.anv"):
        shutil.copyfile(root / "tests" / "stage1" / name, work / name)

    path = [root / "self-host", pathlib.Path(args.platform).resolve(), root / "stdlib"]
    env = dict(os.environ, ANVIL_PATH=";".join(map(str, path)))
    result = subprocess.run([str(pathlib.Path(args.anvil).resolve()), "test", f"{args.name}.anv"],
                            cwd=work, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    output = result.stdout.decode("utf-8", errors="replace")
    print(output)
    if result.returncode != 0:
        return 1
    # `anvil test` is content with a file that has no tests. This is not.
    if not re.search(r"^[1-9]\d* passed, 0 failed", output, re.M):
        print("FAIL: no test ran", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
