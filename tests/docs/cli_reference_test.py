#!/usr/bin/env python3
"""Checks that docs/CLI.md has every command and option that `anvil help` and
`anvilc --help` list, and none that they do not.

Usage: cli_reference_test.py --anvil <path> --anvilc <path> --reference <CLI.md>
"""

import argparse
import pathlib
import re
import subprocess
import sys

OPTION = re.compile(r"(?<![\w-])--?[A-Za-z][\w-]*")


def options(text: str) -> set[str]:
    return set(OPTION.findall(text))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvil", required=True)
    parser.add_argument("--anvilc", required=True)
    parser.add_argument("--reference", required=True)
    args = parser.parse_args()

    def output(*command: str) -> str:
        return subprocess.run(command, capture_output=True, text=True, check=True).stdout

    text = pathlib.Path(args.reference).read_text(encoding="utf-8")
    anvil, found, compiler = text.partition("\n## `anvilc`\n")
    compiler = compiler.partition("\n## ")[0]
    if not found:
        sys.exit(f"FAIL: {args.reference} has no section `anvilc`")
    headings = "\n".join(re.findall(r"^### (.*)$", anvil, re.M))
    table = "\n".join(line.split("|")[1] for line in compiler.splitlines() if line.startswith("| `-"))

    help_text = output(args.anvil, "help")
    commands = set(re.findall(r"^  ([a-z]+) ", help_text, re.M))
    compiler_help = output(args.anvilc, "--help").partition("options:")[2]
    listed = "\n".join(re.findall(r"^  (-.*?)(?:  |$)", compiler_help, re.M))
    kinds = re.search(r"--emit=<kind>\s+(.*?)\(default", compiler_help, re.S)[1]

    failures = []
    for what, has, wants in (
        ("command of anvil", set(re.findall(r"`anvil ([a-z]+)", headings)) - {"help"}, commands),
        ("option of anvil", options(headings), options(help_text)),
        ("option of anvilc", options(table), options(listed)),
        ("kind of --emit", set(re.findall(r"^\| `([a-z][a-z-]*)` \|", compiler, re.M)),
         set(re.findall(r"[a-z][a-z-]*", kinds))),
    ):
        if not wants:
            failures.append(f"cannot find any {what} in the program's help")
        failures += [f"{what} missing from the reference: {name}" for name in sorted(wants - has)]
        failures += [f"{what} that the program does not list: {name}" for name in sorted(has - wants)]
    if failures:
        print("\n".join(["FAIL:", *failures]), file=sys.stderr)
        return 1
    print(f"{len(commands)} commands and {len(options(listed))} compiler options documented")
    return 0


if __name__ == "__main__":
    sys.exit(main())
