#!/usr/bin/env python3
"""Stage 0 vs Stage 1: the same errors, in the same words, at the same places.

stage1_diff_test.py compares what the two front ends produce for valid programs
and only their verdict on invalid ones. This test covers the invalid ones: the
complete diagnostic output, as text and as JSON, and the exit code.

Two sources of invalid programs:

  * diagnostics_cases.txt, written so that together the cases print every
    message in self-host/messages.anv. That is checked, so a message added there
    without a case fails the test.
  * mutations: tokens deleted, doubled, swapped or replaced in valid programs,
    with a fixed seed. These mostly exercise recovery - which further errors
    are reported after the first - where hand-written cases are weakest.

A case whose name starts with `after_freeze_` is about something Stage 0 does not have
(D-0052). It is not run on Stage 0, but counts as printing its messages.

Usage: diagnostics_test.py --anvilc <stage0> --stage1 <stage1> --root <repo>
                           --workdir <dir> [--mutants N] [--seed N]
                           [--names stage0,stage1]

--names is for comparing two other stages, such as Stage 1 and Stage 2: it says what
to call the compilers given as --anvilc and --stage1.
"""

import argparse
import concurrent.futures
import json
import os
import pathlib
import random
import re
import shutil
import subprocess
import sys

# Messages no input can be made to print through the front end alone.
UNREACHABLE = {
    "M_NOT_IN_PROGRAM": "the loader has already failed when a module is missing",
    "M_NOT_ADDRESSABLE": "guards lowering against a checker bug",
    "M_CANNOT_OPEN": "needs a missing input; see stage1_driver_test.py",
    "M_NO_BACKEND": "driver; see stage1_driver_test.py",
    "M_BACKEND_LAUNCH": "driver; see stage1_driver_test.py",
    "M_NO_TEMP": "needs an unwritable temporary directory",
    "M_FORMATTER_BUG": "guards against a formatter bug",
}

# What to call the two compilers.
NAMES = ["stage0", "stage1"]

# Valid programs to mutate: between them they use every construct.
SEEDS = [
    "tests/golden/choices.anv",
    "tests/golden/control_flow.anv",
    "tests/golden/structs.anv",
    "tests/golden/strings.anv",
    "stdlib/std/buf.anv",
]

TOKEN = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|#[^\n]*|\w+|::|:=|->|\.\.|&&|\|\||[^\w\s]|\n')


def parse_cases(text):
    cases = {}
    files = None
    lines = None
    for line in text.splitlines():
        if line.startswith("=== "):
            files = cases.setdefault(line[4:].strip(), {})
            lines = files.setdefault("main.anv", [])
        elif line.startswith("--- ") and files is not None:
            lines = files.setdefault(line[4:].strip(), [])
        elif lines is not None:
            lines.append(line)
    return cases


def mutate(source, rng):
    spans = [m.span() for m in TOKEN.finditer(source) if not m.group().startswith("#")]
    a, b = rng.choice(spans)
    c, d = rng.choice(spans)
    kind = rng.randrange(4)
    if kind == 0:
        return source[:a] + source[b:]
    if kind == 1:
        return source[:b] + " " + source[a:b] + source[b:]
    if kind == 2:
        return source[:a] + source[c:d] + source[b:]
    if a > c:
        a, b, c, d = c, d, a, b
    if a == c:
        return source[:a] + source[b:]
    return source[:a] + source[c:d] + source[b:c] + source[a:b] + source[d:]


def run(compiler, args, cwd, env):
    try:
        done = subprocess.run([compiler, *args], capture_output=True, cwd=cwd, env=env, timeout=60)
    except subprocess.TimeoutExpired:
        return ("timeout", b"", b"")
    return (done.returncode, done.stdout, done.stderr)


def compare(name, cwd, stage0, stage1, env):
    """Returns (problem or None, Stage 1's text diagnostics, rejected?)."""
    text = ["--check", "main.anv"]
    as_json = ["--check", "--diagnostics=json", "main.anv"]
    want, got = run(stage0, text, cwd, env), run(stage1, text, cwd, env)
    problem = None
    if want != got:
        left = want[2].decode(errors="replace").splitlines()
        right = got[2].decode(errors="replace").splitlines()
        detail = [f"{name}: exit {want[0]} vs {got[0]}"]
        for i in range(max(len(left), len(right))):
            w = left[i] if i < len(left) else "<missing>"
            g = right[i] if i < len(right) else "<missing>"
            if w != g:
                detail += [f"  line {i + 1}: {NAMES[0]} {w!r}", f"            {NAMES[1]} {g!r}"]
                break
        problem = "\n".join(detail)
    else:
        want, got = run(stage0, as_json, cwd, env), run(stage1, as_json, cwd, env)
        if want != got:
            problem = f"{name}: the JSON output differs\n  {want[1][:300]}\n  {got[1][:300]}"
        else:
            # Raw source bytes can reach a message, so this is not always UTF-8.
            json.loads(got[1].decode(errors="replace"))
    return problem, got_text(stage1, text, cwd, env) if problem else want_text(want), want[0] != 0


def got_text(compiler, args, cwd, env):
    return run(compiler, args, cwd, env)[2].decode(errors="replace")


def want_text(result):
    diagnostics = json.loads(result[1].decode(errors="replace"))["diagnostics"]
    return "\n".join(
        text for d in diagnostics
        for text in [d["message"], *(n["message"] for n in d.get("notes", [])), *d.get("help", [])]
    )


def message_table(root):
    text = (root / "self-host" / "messages.anv").read_text(encoding="utf-8")
    table = {}
    for name, template in re.findall(r'if id == (M_\w+) \{ return "((?:\\.|[^"\\])*)" \}', text):
        template = template.replace('\\"', '"').replace("\\\\", "\\")
        parts = re.split(r"\$\d", template)
        table[name] = re.compile(".*?".join(re.escape(p) for p in parts))
    declared = set(re.findall(r"^(?:pub )?(M_\w+) ::", text, re.M))
    assert declared == set(table), f"messages.anv: {declared ^ set(table)}"
    return table


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvilc", required=True)
    parser.add_argument("--stage1", required=True)
    parser.add_argument("--root", required=True)
    parser.add_argument("--workdir", required=True)
    parser.add_argument("--mutants", type=int, default=400)
    parser.add_argument("--seed", type=int, default=20251225)
    parser.add_argument("--names", default=",".join(NAMES))
    args = parser.parse_args()
    NAMES[:] = args.names.split(",")

    stage0 = str(pathlib.Path(args.anvilc).resolve())
    stage1 = str(pathlib.Path(args.stage1).resolve())
    root = pathlib.Path(args.root).resolve()
    workdir = pathlib.Path(args.workdir).resolve()
    if workdir.exists():
        shutil.rmtree(workdir)
    env = dict(os.environ, ANVIL_PATH=str(root / "stdlib"))

    jobs = []
    cases = parse_cases((pathlib.Path(__file__).parent / "diagnostics_cases.txt")
                        .read_text(encoding="utf-8"))
    for name, files in cases.items():
        for path, lines in files.items():
            target = workdir / "cases" / name / path
            target.parent.mkdir(parents=True, exist_ok=True)
            ending = "\r\n" if name == "windows_lines" else "\n"
            target.write_bytes((ending.join(lines) + ending).encode("utf-8"))
        jobs.append((name, workdir / "cases" / name))

    rng = random.Random(args.seed)
    seeds = [(root / s).read_text(encoding="utf-8") for s in SEEDS]
    for number in range(args.mutants):
        source = seeds[number % len(seeds)]
        for _ in range(rng.randint(1, 2)):
            source = mutate(source, rng)
        target = workdir / "mutants" / f"{number:04d}"
        target.mkdir(parents=True)
        (target / "main.anv").write_bytes(source.encode("utf-8"))
        jobs.append((f"mutant {number:04d}", target))

    def reference(name):
        return stage1 if name.startswith("after_freeze_") and NAMES[0] == "stage0" else stage0

    # Each comparison is four short processes; leave room for other tests.
    with concurrent.futures.ThreadPoolExecutor(max(2, (os.cpu_count() or 4) // 2)) as pool:
        results = list(pool.map(lambda j: compare(j[0], j[1], reference(j[0]), stage1, env), jobs))

    problems = [problem for problem, _, _ in results if problem]
    printed = "\n".join(text for _, text, _ in results[: len(cases)])
    for (name, _), (_, _, rejected) in zip(jobs[: len(cases)], results):
        if not rejected:
            problems.append(f"{name}: a case that {NAMES[0]} accepts tests nothing")
    for name, pattern in message_table(root).items():
        if name not in UNREACHABLE and not pattern.search(printed):
            problems.append(f"no case prints {name} ({pattern.pattern})")

    if problems:
        print(f"FAIL: {len(problems)} problem(s):\n", file=sys.stderr)
        for problem in problems[:40]:
            print(problem, file=sys.stderr)
        return 1
    rejected = sum(r for _, _, r in results[len(cases):])
    print(f"{'/'.join(NAMES)} print the same diagnostics: {len(cases)} case(s) covering "
          f"{len(message_table(root)) - len(UNREACHABLE)} message(s), and {args.mutants} "
          f"mutant(s) of which {rejected} are invalid")
    return 0


if __name__ == "__main__":
    sys.exit(main())
