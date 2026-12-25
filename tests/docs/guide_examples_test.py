#!/usr/bin/env python3
"""Compiles every Anvil example in docs/GUIDE.md, so the guide cannot rot.

The guide promises that its examples work. This test keeps that promise
honest: if a language change breaks an example, the build fails.

Which blocks get checked:

  ```anvil            A complete program when its first line is `module ...`;
                      type-checked on its own with `anvilc --check`. Blocks
                      that are fragments (anything else) are illustrative and
                      are skipped.

  ```anvil file=PATH  Part of a multi-file example. Blocks sharing the nearest
                      preceding heading are written into one directory tree at
                      their given paths, then every file declaring `main` is
                      type-checked there, so imports resolve exactly as they
                      would for a reader following along.

Usage: guide_examples_test.py --anvilc <path> --guide <GUIDE.md> --workdir <dir>
"""

import argparse
import pathlib
import re
import subprocess
import sys

FENCE_OPEN = re.compile(r"^```anvil(?:\s+(?P<info>.*))?$")
FILE_ATTR = re.compile(r"file=(?P<path>\S+)")


def extract_blocks(text: str):
    """Fenced anvil blocks, with the heading each one sits under."""
    blocks = []
    heading = "(top)"
    lines = text.splitlines()
    index = 0
    while index < len(lines):
        line = lines[index]
        if line.startswith("#"):
            heading = line.lstrip("#").strip()
            index += 1
            continue
        opened = FENCE_OPEN.match(line)
        if not opened:
            index += 1
            continue
        first_body_line = index + 2  # 1-based line number of the block's first line
        index += 1
        body = []
        while index < len(lines) and not lines[index].startswith("```"):
            body.append(lines[index])
            index += 1
        blocks.append(
            {
                "line": first_body_line,
                "info": (opened.group("info") or "").strip(),
                "code": "\n".join(body) + "\n",
                "heading": heading,
            }
        )
        index += 1
    return blocks


def check(anvilc: str, target: pathlib.Path, cwd: pathlib.Path):
    return subprocess.run(
        [anvilc, "--check", str(target)], capture_output=True, text=True, cwd=str(cwd)
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvilc", required=True)
    parser.add_argument("--guide", required=True)
    parser.add_argument("--workdir", required=True)
    args = parser.parse_args()

    # Resolved up front: every check below runs with cwd set to the example's
    # own directory, so a relative compiler path would not survive.
    anvilc = str(pathlib.Path(args.anvilc).resolve())
    guide = pathlib.Path(args.guide).resolve()
    workdir = pathlib.Path(args.workdir).resolve()
    workdir.mkdir(parents=True, exist_ok=True)

    blocks = extract_blocks(guide.read_text(encoding="utf-8"))
    if not blocks:
        print(f"FAIL: no anvil code blocks found in {guide}", file=sys.stderr)
        return 1

    failures = []
    checked = 0
    skipped = 0

    # --- single-block complete programs ---------------------------------
    for number, block in enumerate(blocks):
        if FILE_ATTR.search(block["info"]):
            continue
        if not block["code"].lstrip().startswith("module "):
            skipped += 1
            continue
        case_dir = workdir / f"solo_{number:02d}"
        case_dir.mkdir(parents=True, exist_ok=True)
        source = case_dir / "example.anv"
        source.write_text(block["code"], encoding="utf-8")
        result = check(anvilc, source, case_dir)
        checked += 1
        if result.returncode != 0:
            failures.append(
                f"{guide.name}:{block['line']} (under '{block['heading']}')\n"
                f"{result.stdout}{result.stderr}"
            )

    # --- multi-file examples, grouped by heading -------------------------
    groups: dict[str, list[dict]] = {}
    for block in blocks:
        attr = FILE_ATTR.search(block["info"])
        if attr:
            block = dict(block, path=attr.group("path"))
            groups.setdefault(block["heading"], []).append(block)

    for heading, members in groups.items():
        slug = re.sub(r"[^a-z0-9]+", "_", heading.lower()).strip("_")[:40]
        tree = workdir / f"multi_{slug}"
        tree.mkdir(parents=True, exist_ok=True)
        for block in members:
            destination = tree / block["path"]
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_text(block["code"], encoding="utf-8")

        entries = [b for b in members if "main ::" in b["code"]] or members
        for block in entries:
            result = check(anvilc, tree / block["path"], tree)
            checked += 1
            if result.returncode != 0:
                failures.append(
                    f"{guide.name}:{block['line']} ({block['path']}, under '{heading}')\n"
                    f"{result.stdout}{result.stderr}"
                )

    if failures:
        print(f"FAIL: {len(failures)} guide example(s) do not compile:\n", file=sys.stderr)
        for failure in failures:
            print(failure, file=sys.stderr)
        return 1

    print(f"guide examples OK: {checked} program(s) type-checked, {skipped} fragment(s) skipped")
    return 0


if __name__ == "__main__":
    sys.exit(main())
