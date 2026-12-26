#!/usr/bin/env python3
"""Stage 0 vs Stage 1 with `-g` and `--checks`: the same positions, the same checks.

Both flags are work for the front end (D-0044). It inserts the checks, and it says
where everything came from; the code generator only sees the MIR text that results.
So with either flag, and with both, the two compilers have to agree on:

  1. **MIR** of every .anv file in the tree, positions included.
  2. **LLVM IR** of the same files, byte for byte, with the debug info in it. For Stage 0
     no MIR text is involved, so this also covers what the text has to carry.
  3. **Objects** for other targets, whose debug formats and C types differ.
  4. **Failures.** One program for every way in which a check can fail, or just not fail:
     the same exit code, output and message, with the same trace. The messages are also
     compared with what is written here, so that being wrong together does not pass.
  5. **Negative controls.** Stage 1s that get a check, the trace, a position or a scope
     wrong are each caught by the comparison meant for it.

Usage: flags_test.py --anvilc <stage0> --stage1 <stage1> --root <repo>
                     --platform <dir> --workdir <dir>
"""

import argparse
import concurrent.futures
import os
import pathlib
import shutil
import subprocess
import sys

from stage1_diff_test import SEARCH_DIRS, mir_line_agrees, mir_lines_agree

SUFFIX = ".exe" if sys.platform == "win32" else ""
FLAGS = [["-g"], ["--checks"], ["-g", "--checks"]]
TARGETS = ["x86_64-unknown-linux-gnu", "x86_64-pc-windows-msvc", "aarch64-apple-darwin",
           "wasm32-unknown-unknown"]

# Its argument, a letter, chooses what goes wrong.
FAILURES = """module failures

use std.io
use parts.deeper

Node :: struct {
    value: i32
    next: ^Node
    cells: [4]u8
}

Shape :: choice {
    Line(from: ^Node, length: i64)
    Empty
}

table: [3]i64
nothing: ^Node

pick :: fn(items: []Node, at: u32) -> Node {
    return items[at]
}

length :: fn(s: Shape) -> i64 {
    match s {
        Line(from, long) -> { return long / cast(i64, from^.value) }
        Empty -> { return 0 }
    }
}

main :: fn(argc: i32, argv: ^^u8) -> i32 {
    nodes: [2]Node
    node := &nodes[0]
    all: []Node
    all.ptr = node
    all.len = 2
    zero := argc - 2
    wide: u64 = 1
    what := argv[1][0]
    io.println("start")
CASES
    # None of these is wrong.
    past := &nodes[2]
    also := &all[argc]
    io.println("fine")
    return cast(i32, past - 1 == node + 1) + cast(i32, node^.cells[3]) + 5
}
"""

DEEPER = """module parts.deeper

pub halve :: fn(by: i32) -> i32 {
    total := 7
    while total / by > 1 {
        total -= 1
    }
    return total
}

pub each :: fn(count: usize, f: fn(i32) -> i32) -> i32 {
    sum := 0
    for i in cast(usize, 0)..count {
        sum += f(cast(i32, i) - 1)
    }
    return sum
}
"""

# What happens, the statement that does it, and the functions in the trace.
CASES = [
    ("index 2 is out of bounds; the length is 2", "nodes[argc].value = 1", ["main"]),
    ("index -1 is out of bounds; the length is 2", "return nodes[zero - 1].value", ["main"]),
    ("index 18446744073709551615 is out of bounds; the length is 3",
     "table[wide - 2] = 1", ["main"]),
    ("index 3 is out of bounds; the length is 3", "table[argc + 1] += 1", ["main"]),
    ("index 9 is out of bounds; the length is 2", "return pick(all, 9).value",
     ["failures.pick", "main"]),
    ("index 3 is out of bounds; the length is 2", "after := &nodes[argc + 1]", ["main"]),
    ("index 3 is out of bounds; the length is 2", "after := &all[3]", ["main"]),
    ("index 4 is out of bounds; the length is 4", "nodes[1].cells[argc * 2] = 1", ["main"]),
    ("null pointer used", "return node^.next^.value", ["main"]),
    ("null pointer used", "node^.next^.next^.value = 1", ["main"]),
    ("null pointer used", "return nothing[1].value", ["main"]),
    ("null pointer used", "copy := nothing^", ["main"]),
    ("null pointer used", "f: fn() -> i32\n        return 1 + f()", ["main"]),
    ("division by zero", "return argc / zero", ["main"]),
    ("division by zero", "return argc % zero", ["main"]),
    ("division by zero", "argc /= zero", ["main"]),
    ("division by zero", "wide %= cast(u64, zero)", ["main"]),
    ("division by zero", "return cast(i32, length(Shape.Line(node, 5)))",
     ["failures.length", "main"]),
    ("division by zero", "return deeper.halve(zero)", ["parts.deeper.halve", "main"]),
    ("division by zero", "return deeper.each(4, deeper.halve)",
     ["parts.deeper.halve", "parts.deeper.each", "main"]),
]

# (file, right, wrong, the flags and the comparison that has to notice)
SABOTAGE = {
    "an index equal to the length passes": (
        "lower.anv", "    comparison: u32 = 10 ", "    comparison: u32 = 9 ",
        ["--checks"], "failures"),
    "the trace is off by a line": (
        "lower.anv", "    line := index + 1\n", "    line := index + 2\n",
        ["--checks"], "failures"),
    "null pointers are not noticed": (
        "lower.anv", "    fail_if(l, failed, l^.runtime.null_failed, l^.m^.scratch_count, at)\n",
        "", ["--checks"], "failures"),
    "assignments are where their target is": (
        "lower.anv", "store(l, addr, value, target_type, n^.qual_begin)",
        "store(l, addr, value, target_type, n^.begin)", ["-g"], "ir"),
    "variables are known in the whole function": (
        "lower.anv", "    l^.scope_begin = n^.begin\n",
        "    if n^.begin < l^.scope_begin || l^.scope_begin == 0 { l^.scope_begin = n^.begin }\n",
        ["-g"], "ir"),
    "fields have no names of their own": (
        "mir.anv", "print_name_location(table, m^.name_begin, m^.name_len, m^.at)",
        "print_name_location(table, m^.name_begin, 1, m^.at)", ["-g"], "ir"),
}


def first_difference(want, got):
    want, got = want.splitlines(), got.splitlines()
    for number, (w, g) in enumerate(zip(want, got), 1):
        if w != g and not mir_line_agrees(w, g):
            return f"line {number}:\n    stage0 {w:.300}\n    stage1 {g:.300}"
    return f"{len(want)} lines and {len(got)}"


class Comparison:
    def __init__(self, stage0, root, platform, workdir):
        self.stage0 = stage0
        self.root = root
        self.workdir = workdir
        env = {k: v for k, v in os.environ.items() if not k.startswith("ANVIL_STAGE1")}
        # Compilers built here do not live beside anvilc and stdlib/. Always ';'.
        self.env = dict(env, ANVIL_PATH=f"{platform};{root / 'stdlib'}", ANVIL_BACKEND=stage0)
        self.sources = sorted(p for d in SEARCH_DIRS for p in (root / d).rglob("*.anv"))
        self.compared = {"mir": 0, "ir": 0, "debug info": 0}

    def run(self, *command, cwd=None):
        return subprocess.run([str(part) for part in command], capture_output=True, text=True,
                              encoding="utf-8", errors="replace", env=self.env,
                              cwd=cwd or self.root, timeout=300)

    def mir(self, stage1, source, flags):
        want, got = (self.run(c, "--emit=mir", *flags, source) for c in (self.stage0, stage1))
        if want.returncode == 0:
            self.compared["mir"] += 1
        if (want.returncode, want.stderr) != (got.returncode, got.stderr):
            return f"exit code {want.returncode} and {got.returncode}\n{want.stderr}{got.stderr}"
        if not mir_lines_agree(want.stdout, got.stdout):
            return first_difference(want.stdout, got.stdout)
        return None

    def ir(self, stage1, source, flags):
        name = "_".join(source.relative_to(source.anchor).parts[-4:])
        # The controls run this at the same time on the same file.
        outs = [self.workdir / f"{pathlib.Path(stage1).parent.name}.{name}{''.join(flags)}.{n}.ll"
                for n in (0, 1)]
        want, got = (self.run(compiler, "--emit=llvm-ir", *flags, source, "-o", out)
                     for compiler, out in zip((self.stage0, stage1), outs))
        if (want.returncode, want.stderr) != (got.returncode, got.stderr):
            return f"exit code {want.returncode} and {got.returncode}\n{want.stderr}{got.stderr}"
        if want.returncode != 0:
            return None
        texts = [out.read_text(encoding="utf-8") for out in outs]
        for out in outs:
            out.unlink()
        self.compared["ir"] += 1
        if "DILocalVariable(" in texts[0]:
            self.compared["debug info"] += 1
        return None if texts[0] == texts[1] else first_difference(*texts)

    def objects(self, stage1, source, flags):
        problems = []
        for target in TARGETS:
            files = []
            for number, compiler in enumerate((self.stage0, stage1)):
                files.append(self.workdir / f"{target}{''.join(flags)}.{number}.o")
                done = self.run(compiler, "--emit=obj", f"--target={target}", *flags, source,
                                "-o", files[-1])
                if done.returncode != 0:
                    return [f"{target} {flags}: {done.stderr}"]
            if files[0].read_bytes() != files[1].read_bytes():
                problems.append(f"{target} {flags}: the object files differ")
        return problems

    def failures(self, stage1, name, levels):
        """Every case with both compilers; what is wrong with Stage 1's, or with both."""
        directory = self.workdir / name
        (directory / "parts").mkdir(parents=True)
        (directory / "parts" / "deeper.anv").write_text(DEEPER, encoding="utf-8", newline="\n")
        cases = "".join(f"    if what == '{chr(97 + n)}' {{\n        {statement}\n    }}\n"
                        for n, (_, statement, _) in enumerate(CASES))
        source = directory / "failures.anv"
        text = FAILURES.replace("CASES\n", cases)
        source.write_text(text, encoding="utf-8", newline="\n")

        problems = []
        for flags in levels:
            programs = []
            for number, compiler in enumerate((self.stage0, stage1)):
                programs.append(directory / f"program{number}{''.join(flags)}{SUFFIX}")
                done = self.run(compiler, *flags, source.name, "-o", programs[-1], cwd=directory)
                if done.returncode != 0:
                    return [f"{flags}: {done.stderr}"]
            for number in range(len(CASES) + 1):
                want, got = (self.run(program, chr(97 + number)) for program in programs)
                label = f"{flags}, " + (CASES[number][1] if number < len(CASES) else "no failure")
                if (want.returncode, want.stdout, want.stderr) != \
                        (got.returncode, got.stdout, got.stderr):
                    problems.append(f"{label}:\n  stage0 {want.returncode} {want.stdout!r} "
                                    f"{want.stderr!r}\n  stage1 {got.returncode} {got.stdout!r} "
                                    f"{got.stderr!r}")
                    continue
                if number == len(CASES):
                    if (got.returncode, got.stdout, got.stderr) != (6, "start\nfine\n", ""):
                        problems.append(f"{label}: {got}")
                    continue
                message, _, trace = CASES[number]
                lines = got.stderr.splitlines()
                functions = [line.split()[1] for line in lines[1:]]
                line = 1 + text[:text.index(CASES[number][1])].count("\n") \
                    + CASES[number][1].count("\n")
                if got.returncode == 0 or got.stdout != "start\n" \
                        or lines[0] != f"panic: {message}" or functions != trace \
                        or f"(failures.anv:{line}:" not in lines[-1]:
                    problems.append(f"{label}: both stages give {got.returncode} {got.stderr!r}")
        return problems


def main():
    parser = argparse.ArgumentParser()
    for name in ("--anvilc", "--stage1", "--root", "--platform", "--workdir"):
        parser.add_argument(name, required=True)
    args = parser.parse_args()
    stage0, stage1 = (str(pathlib.Path(p).resolve()) for p in (args.anvilc, args.stage1))
    root, platform, workdir = (pathlib.Path(p).resolve()
                               for p in (args.root, args.platform, args.workdir))
    if workdir.exists():
        shutil.rmtree(workdir)
    workdir.mkdir(parents=True)
    both = Comparison(stage0, root, platform, workdir)
    problems = []

    def compare(job):
        kind, source, flags = job
        problem = getattr(both, kind)(stage1, source, flags)
        return problem and f"{source.relative_to(root)} {' '.join(flags)} ({kind}): {problem}"

    jobs = [(kind, source, flags) for source in both.sources for flags in FLAGS
            for kind in ("mir", "ir")]
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        problems += [p for p in pool.map(compare, jobs) if p]
    compared = dict(both.compared)
    if not all(compared.values()):
        problems.append(f"nothing was compared: {compared}")

    problems += both.failures(stage1, "failures", [["--checks"], ["--checks", "-O2"],
                                                   ["--checks", "-g"]])
    sample = workdir / "failures" / "failures.anv"
    for flags in FLAGS:
        problems += both.objects(stage1, sample, flags)

    # --- negative controls ----------------------------------------------
    def control(item):
        number, (what, (file, right, wrong, flags, kind)) = item
        directory = workdir / f"control{number}"
        shutil.copytree(root / "self-host", directory / "self-host")
        target = directory / "self-host" / file
        text = target.read_bytes().decode().replace("\r\n", "\n")
        if text.count(right) != 1:
            return f"{file} no longer has the line that the control '{what}' changes"
        target.write_bytes(text.replace(right, wrong).encode())
        bad = directory / ("anvilc" + SUFFIX)
        done = both.run(stage0, directory / "self-host" / "main.anv", "-o", bad)
        if done.returncode != 0:
            return f"control '{what}' does not build: {done.stderr}"
        if kind == "failures":
            caught = both.failures(bad, f"control{number} failures", [flags])
        else:
            caught = both.ir(bad, sample, flags)
        return None if caught else f"not caught: {what}"

    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        problems += [p for p in pool.map(control, enumerate(SABOTAGE.items())) if p]

    if problems:
        print(f"FAIL: {len(problems)} problem(s):\n", file=sys.stderr)
        for problem in problems[:20]:
            print(problem, file=sys.stderr)
        return 1
    print(f"stage0/stage1 agree with -g, --checks and both: {compared['mir']} MIR and "
          f"{compared['ir']} LLVM IR module(s) of {len(both.sources)} files, "
          f"{compared['debug info']} of them with variables; objects for {len(TARGETS)} "
          f"targets, {len(CASES)} failures; {len(SABOTAGE)} controls are caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
