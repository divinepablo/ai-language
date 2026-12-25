#!/usr/bin/env python3
"""Compiles every Anvil example in a document under docs/, so it cannot rot.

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

  ```text output      What the program just above prints. That program is built and
                      run, and its output must match exactly.

Usage: guide_examples_test.py --anvilc <path> --guide <GUIDE.md> --workdir <dir>
"""

import argparse
import pathlib
import re
import subprocess
import sys

FENCE_OPEN = re.compile(r"^```anvil(?:\s+(?P<info>.*))?$")
OUTPUT_FENCE = "```text output"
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
        if line == OUTPUT_FENCE:
            end = lines.index("```", index)
            blocks[-1]["output"] = "\n".join(lines[index + 1 : end]) + "\n"
            index = end + 1
            continue
        opened = FENCE_OPEN.match(line)
        if not opened:
            if line.startswith("```"):  # another language, where '#' is no heading
                index = lines.index("```", index + 1)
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


def check(anvilc: str, target: pathlib.Path, cwd: pathlib.Path, output: str | None) -> str:
    """What is wrong with the program: compiler messages, or output unlike `output`."""
    exe = cwd / "example.exe"
    mode = ["--check"] if output is None else ["--checks", "-o", str(exe)]
    result = subprocess.run(
        [anvilc, str(target), *mode], capture_output=True, text=True, cwd=str(cwd)
    )
    if result.returncode != 0:
        return f"{result.stdout}{result.stderr}" or f"exit code {result.returncode}"
    if output is None:
        return ""
    ran = subprocess.run([str(exe)], capture_output=True, text=True, cwd=str(cwd), timeout=60)
    if ran.returncode != 0:
        return f"the program exited with {ran.returncode}\n{ran.stdout}{ran.stderr}"
    return "" if ran.stdout == output else f"it prints:\n{ran.stdout}"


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
        problem = check(anvilc, source, case_dir, block.get("output"))
        checked += 1
        if problem:
            failures.append(
                f"{guide.name}:{block['line']} (under '{block['heading']}')\n"
                f"{problem}"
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
            problem = check(anvilc, tree / block["path"], tree, block.get("output"))
            checked += 1
            if problem:
                failures.append(
                    f"{guide.name}:{block['line']} ({block['path']}, under '{heading}')\n"
                    f"{problem}"
                )

    if failures:
        print(f"FAIL: {len(failures)} example(s) in {guide.name} are wrong:\n", file=sys.stderr)
        for failure in failures:
            print(failure, file=sys.stderr)
        return 1

    print(f"{guide.name} OK: {checked} program(s) checked, {skipped} fragment(s) skipped")
    return 0


if __name__ == "__main__":
    sys.exit(main())
