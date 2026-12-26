#!/usr/bin/env python3
"""Compares what the self-hosted compiler prints with what it printed before.

The files in recorded/ hold the output for the programs that tests/bootstrap/ uses to
compare Stage 1 with Stage 0, so a change shows up without Stage 0 as well:

  * diagnostics.txt: every error message there is, from the invalid programs in
    tests/bootstrap/diagnostics_cases.txt.
  * <directory>/<name>.txt: the tokens, tree, types and MIR of tests/<directory>/<name>.anv,
    for tests/bootstrap/corpus/ and tests/golden/. The MIR has positions, as under -g, and
    for some files the checks of --checks. The standard library's part is left out, so
    that changing the library does not change these files.

After an intended change, run it with --update and look at the difference in Git: it is
exactly what the change does to the compiler's output.

Usage: recorded_test.py --anvilc <stage1> --root <repo> --workdir <dir> [--update]
"""

import argparse
import concurrent.futures
import difflib
import os
import pathlib
import re
import shutil
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "bootstrap"))
from diagnostics_test import UNREACHABLE, message_table, parse_cases

RECORDED = pathlib.Path(__file__).resolve().parent / "recorded"
INPUTS = ["tests/bootstrap/corpus", "tests/golden"]

# The files whose MIR is also recorded with --checks: between them they have an index, a
# pointer, a divisor and a slice bound of every kind.
CHECKED = {"aggregates", "control_flow", "expressions", "strings"}


def run(compiler, args, cwd):
    """The exit code and everything printed. The search path is only the standard library."""
    env = {name: value for name, value in os.environ.items() if name != "ANVIL_PATH"}
    done = subprocess.run([compiler, *args], cwd=cwd, env=env, timeout=60,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    # Source bytes that are not UTF-8 can be in a message.
    text = done.stdout.decode("utf-8", errors="surrogateescape").replace("\r\n", "\n")
    return done.returncode, text


def own_trees(text):
    """The `(file ...)` blocks of --emit=ast, without the standard library's."""
    blocks = re.split(r"^(?=\(file )", text, flags=re.M)
    return "".join(b for b in blocks if not b.startswith("(file (module std."))


def own_mir(text):
    """MIR with positions, without what is from the standard library's files."""
    library = set(re.findall(r'^file (f\d+) ".*[/\\]stdlib[/\\]', text, re.M))
    # The payload structs of a choice have no position; they go where the choice goes.
    library_types = {name for name, file in re.findall(r"^type @(\S+) = .* !(f\d+):", text, re.M)
                     if file in library}

    def from_library(line):
        if line.startswith("file "):
            return line.split()[1] in library
        if line.startswith("type "):
            name = line.split()[1].removeprefix("@")
            return name in library_types or name.rpartition(".")[0] in library_types
        place = re.search(r" !(f\d+):\d+", line)
        return bool(place) and place[1] in library

    out = []
    skipping = False                    # inside a function of the library
    for line in text.splitlines(keepends=True):
        if line.startswith(("file ", "type ", "global ", "fn ")):
            if from_library(line):
                skipping = line.startswith("fn ")
                continue
        if line.startswith("file "):
            line = line.replace("\\\\", "/")
        if not skipping:
            out.append(line)
        if line == "}\n":
            skipping = False

    # Strings and C functions do not say where they are from; keep what is still used.
    used = "".join(line for line in out if not line.startswith("extern "))
    names = set(re.findall(r" str (s\d+)", used)) | set(re.findall(r"@([\w.]+)", used))
    return "".join(line for line in out
                   if not line.startswith(("str ", "extern fn @"))
                   or re.match(r"(?:str |extern fn @)([\w.]+)", line)[1] in names)


def describe(compiler, root, source):
    """What is recorded for one valid or invalid program."""
    sections = []
    views = [("tokens", ["--emit=tokens"], None), ("ast", ["--emit=ast"], own_trees),
             ("types", ["--emit=types"], None), ("mir -g", ["--emit=mir", "-g"], own_mir)]
    if source.stem in CHECKED:
        views.append(("mir -g --checks", ["--emit=mir", "-g", "--checks"], own_mir))
    for title, options, select in views:
        code, text = run(compiler, [*options, source.name], source.parent)
        if code == 0 and select:
            text = select(text)
        sections.append(f"=== {title}" + (f": exit code {code}" if code else "") + f"\n{text}")
    return "".join(sections)


def diagnose(compiler, folder):
    """What is recorded for one of the invalid programs."""
    code, text = run(compiler, ["--check", "main.anv"], folder)
    return code, re.sub(r"^( *--> )(.*)$", lambda m: m[1] + m[2].replace("\\", "/"), text,
                        flags=re.M)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvilc", required=True)
    parser.add_argument("--root", required=True)
    parser.add_argument("--workdir", required=True)
    parser.add_argument("--update", action="store_true")
    args = parser.parse_args()
    compiler = str(pathlib.Path(args.anvilc).resolve())
    root = pathlib.Path(args.root).resolve()
    work = pathlib.Path(args.workdir).resolve()
    shutil.rmtree(work, ignore_errors=True)

    problems = []
    cases = parse_cases((root / "tests/bootstrap/diagnostics_cases.txt")
                        .read_text(encoding="utf-8"))
    for name, files in cases.items():
        for path, lines in files.items():
            target = work / name / path
            target.parent.mkdir(parents=True, exist_ok=True)
            ending = "\r\n" if name == "windows_lines" else "\n"
            target.write_bytes((ending.join(lines) + ending).encode("utf-8"))
    sources = [path for top in INPUTS for path in sorted((root / top).glob("*.anv"))]

    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        diagnosed = list(pool.map(lambda name: diagnose(compiler, work / name), cases))
        described = list(pool.map(lambda path: describe(compiler, root, path), sources))

    printed = "".join(text for _, text in diagnosed)
    for name, (code, text) in zip(cases, diagnosed):
        if code != 1:
            problems.append(f"{name}: exit code {code}; an invalid program gives 1\n{text}")
    for name, pattern in message_table(root).items():
        if name not in UNREACHABLE and not pattern.search(printed):
            problems.append(f"no case in diagnostics_cases.txt prints {name} ({pattern.pattern})")

    actual = {RECORDED / "diagnostics.txt": "".join(
        f"=== {name}\n{text}" for name, (_, text) in zip(cases, diagnosed))}
    for path, text in zip(sources, described):
        actual[RECORDED / path.parent.name / f"{path.stem}.txt"] = text

    if args.update and not problems:
        shutil.rmtree(RECORDED, ignore_errors=True)
        for path, text in actual.items():
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(text.encode("utf-8", errors="surrogateescape"))
        print(f"recorded {len(actual)} files; look at the difference before committing them")
        return 0

    for path in sorted({*actual, *RECORDED.rglob("*.txt")}):
        name = path.relative_to(RECORDED).as_posix()
        if path not in actual:
            problems.append(f"recorded/{name} belongs to no program any more")
            continue
        if not path.exists():
            problems.append(f"nothing is recorded for {name}")
            continue
        want = path.read_bytes().decode("utf-8", errors="surrogateescape").replace("\r\n", "\n")
        if want != actual[path]:
            lines = list(difflib.unified_diff(want.splitlines(), actual[path].splitlines(),
                                              f"recorded/{name}", "now", lineterm="", n=2))
            more = [f"... and {len(lines) - 30} more lines"] if len(lines) > 30 else []
            problems.append("\n".join(lines[:30] + more))

    if problems:
        text = "\n\n".join(problems[:20])
        print(f"FAIL: {len(problems)} problem(s)\n\n{text}\n\nIf this is what the change is "
              f"meant to do, record it with --update.".encode("utf-8", "backslashreplace")
              .decode("utf-8"), file=sys.stderr)
        return 1
    print(f"as recorded: {len(cases)} invalid programs and {len(sources)} others")
    return 0


if __name__ == "__main__":
    sys.exit(main())
