#!/usr/bin/env python3
"""Compiles every Anvil example in a document, so it cannot rot.

The documentation promises that its examples work. This test keeps that promise
honest: if a language change breaks an example, the build fails.

Every ```anvil block is checked. What follows the word `anvil` says how:

  (nothing)           A complete program when it starts with `module ...`;
                      type-checked on its own with `anvilc --check`. Anything
                      else is a fragment: names it does not declare are fine,
                      but it has to parse, as declarations or as statements.

  file=PATH           Part of a multi-file example. Blocks sharing the nearest
                      preceding heading are written into one directory tree at
                      their given paths, in order. Each file declaring `main` is
                      type-checked there, with what came before it, so imports
                      resolve exactly as they would for a reader following along.

  file=PATH project=NAME
                      The same for all blocks of that name in the document, for
                      programs that grow over several sections. Blocks in other
                      languages may have it too, for a program's input.

  should_fail=CODE    The compiler must report this error and no other.

  sketch              Not checked: an example with parts left out.

  ```text output      What the program just above prints. That program is built and
                      run, and its output must match exactly. `args=...` at the end
                      gives it arguments.

Usage: guide_examples_test.py --anvilc <path> --guide <GUIDE.md> --workdir <dir>
"""

import argparse
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys

FENCE = re.compile(r"^```(?P<lang>\S*)\s*(?P<info>.*)$")


def attribute(block: dict, name: str) -> str | None:
    found = re.search(rf"(?:^|\s){name}=(\S+)", block["info"])
    return found[1] if found else None


def extract_blocks(text: str) -> list[dict]:
    """The fenced blocks that matter, with the heading each one sits under."""
    blocks = []
    heading = "(top)"
    lines = text.splitlines()
    index = 0
    while index < len(lines):
        line = lines[index]
        opened = FENCE.match(line)
        if not opened:
            if line.startswith("#"):
                heading = line.lstrip("#").strip()
            index += 1
            continue
        end = lines.index("```", index + 1)
        body = "".join(line + "\n" for line in lines[index + 1 : end])
        lang, info = opened["lang"], opened["info"].strip()
        if lang == "text" and re.match(r"output\b", info):
            blocks[-1]["output"] = body
            blocks[-1]["args"] = info.partition("args=")[2].split()
        elif lang == "anvil" or "file=" in info:
            blocks.append({"lang": lang, "line": index + 2, "info": info, "code": body,
                           "heading": heading})
        index = end + 1
    return blocks


def check(anvilc: str, target: pathlib.Path, cwd: pathlib.Path, block: dict) -> str:
    """What is wrong with the program: compiler messages, or output unlike its own."""
    exe = cwd / "example.exe"
    output = block.get("output")
    mode = ["--check"] if output is None else ["-o", str(exe)]
    # A project's modules are found from its src/, as `anvil` does it.
    environment = dict(os.environ, ANVIL_PATH=str(cwd / "src"))
    result = subprocess.run([anvilc, str(target), *mode], capture_output=True, text=True,
                            cwd=str(cwd), env=environment)
    if result.returncode != 0:
        return f"{result.stdout}{result.stderr}" or f"exit code {result.returncode}"
    if output is None:
        return ""
    ran = subprocess.run([str(exe), *block["args"]], capture_output=True, text=True,
                         cwd=str(cwd), timeout=60)
    if ran.returncode != 0:
        return f"the program exited with {ran.returncode}\n{ran.stdout}{ran.stderr}"
    return "" if ran.stdout == output else f"it prints:\n{ran.stdout}"


def error_codes(anvilc: str, code: str, case_dir: pathlib.Path) -> tuple[list[str], str]:
    """The codes of all errors in a program, and the messages."""
    source = case_dir / "example.anv"
    source.write_text(code, encoding="utf-8")
    result = subprocess.run([anvilc, "--check", "--diagnostics=json", str(source)],
                            capture_output=True, text=True, cwd=str(case_dir))
    found = json.loads(result.stdout)["diagnostics"]
    return [d["code"] for d in found], "\n".join(f"{d['code']}: {d['message']}" for d in found)


def check_fragment(anvilc: str, code: str, case_dir: pathlib.Path) -> str:
    """Whether a piece of a program parses: E00xx and E01xx are what the lexer and the
    parser report."""
    uses = "".join(line for line in code.splitlines(True) if line.startswith("use "))
    rest = "".join(line for line in code.splitlines(True) if not line.startswith("use "))
    problems = []
    for program in (code if code.startswith("module ") else f"module example\n\n{code}",
                    f"module example\n\n{uses}\nexample :: fn() {{\n{rest}}}\n"):
        codes, messages = error_codes(anvilc, program, case_dir)
        if not any(code < "E0200" for code in codes):
            return ""
        problems.append(messages)
    return ("it parses neither as declarations:\n" + problems[0]
            + "\nnor as statements:\n" + problems[1])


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
    programs = fragments = skipped = 0

    def report(block: dict, problem: str) -> None:
        if problem:
            failures.append(f"{guide.name}:{block['line']} (under '{block['heading']}')\n{problem}")

    # --- blocks that stand on their own ----------------------------------
    trees: dict[str, list[dict]] = {}
    for number, block in enumerate(blocks):
        if attribute(block, "file"):
            trees.setdefault(attribute(block, "project") or block["heading"], []).append(block)
            continue
        if "sketch" in block["info"].split():
            skipped += 1
            continue
        case_dir = workdir / f"solo_{number:02d}"
        case_dir.mkdir(parents=True, exist_ok=True)
        expected = attribute(block, "should_fail")
        if expected:
            codes, messages = error_codes(anvilc, block["code"], case_dir)
            programs += 1
            if codes != [expected]:
                report(block, f"it should fail with {expected}, but gives:\n{messages or 'no error'}")
        elif block["code"].lstrip().startswith("module "):
            source = case_dir / "example.anv"
            source.write_text(block["code"], encoding="utf-8")
            programs += 1
            report(block, check(anvilc, source, case_dir, block))
        else:
            fragments += 1
            report(block, check_fragment(anvilc, block["code"], case_dir))

    # --- multi-file examples ---------------------------------------------
    for name, members in trees.items():
        slug = re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")[:40]
        tree = workdir / f"multi_{slug}"
        shutil.rmtree(tree, ignore_errors=True)
        sources = [block for block in members if block["lang"] == "anvil"]
        # Without a program, or outside of its reach, files are checked one by one.
        alone = [b for b in sources if attribute(b, "file").startswith("tests/")]
        entries = [b for b in sources if re.search(r"^main ::", b["code"], re.M)] or sources
        for block in members:
            destination = tree / attribute(block, "file")
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_text(block["code"], encoding="utf-8", newline="\n")
            if block in entries or block in alone:
                programs += 1
                report(block, check(anvilc, destination, tree, block))

    if failures:
        print(f"FAIL: {len(failures)} example(s) in {guide.name} are wrong:\n", file=sys.stderr)
        for failure in failures:
            print(failure, file=sys.stderr)
        return 1

    print(f"{guide.name} OK: {programs} program(s) and {fragments} fragment(s) checked, "
          f"{skipped} skipped")
    return 0


if __name__ == "__main__":
    sys.exit(main())
