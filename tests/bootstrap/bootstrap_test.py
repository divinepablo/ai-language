#!/usr/bin/env python3
"""The bootstrap: the compiler, compiled by itself, is the same compiler.

    Stage 0   the C++ anvilc
    Stage 1   self-host/ compiled by Stage 0
    Stage 2   self-host/ compiled by Stage 1
    Stage 3   self-host/ compiled by Stage 2

Every stage generates code with the same C++ backend: Stages 1 to 3 write MIR text
and run `anvilc --from-mir` on it (D-0038). What this test is about is everything
before that, which from Stage 2 on is Anvil code compiled by Anvil code.

The chain is built at -O0 and at -O2, and at both levels this requires:

  1. **Origin.** Stages 1 to 3 identify as self-hosted, and each writes the
     compiler's MIR with no code generator to run, so no other compiler can have
     done it. Generating code from that text by hand gives the object file that the
     stage's ordinary build gave.
  2. **MIR.** All four stages give byte-identical MIR for the compiler.
  3. **Objects.** The object files of Stages 1, 2 and 3 are byte-identical.
  4. **Binaries.** So are the linked compilers, apart from the time of linking that a
     Windows executable records in its header.
  5. **Behaviour.** For every .anv file in the tree and every kind of output, Stage 1
     and Stage 2 agree on exit code, stdout, stderr and the file written. Stage 1 is
     the -O2 build here and Stage 2 the -O0 one: two builds of the same level are the
     same bytes, by check 4, and would agree whatever they did.
  6. **Negative controls.** The same checks reject a compiler that miscompiles, a
     Stage 2 with one instruction changed, a binary with one byte changed, and
     Stage 0 posing as a later stage.

By hand, after a build: python tests/bootstrap/bootstrap_test.py

Usage: bootstrap_test.py [--anvilc <stage0>] [--stage1 <the build's Stage 1>]
                         [--root <repo>] [--workdir <dir>] [--install <path>]

--install puts the -O2 Stage 2 at <path>, for the stage2.* tests.
"""

import argparse
import concurrent.futures
import hashlib
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys

WINDOWS = sys.platform == "win32"
SUFFIX = ".exe" if WINDOWS else ""
LEVELS = ["-O0", "-O2"]
SEARCH_DIRS = ["stdlib", "self-host", "tests", "docs"]

DUMPS = [
    ["--emit=tokens"],
    ["--emit=ast"],
    ["--emit=types"],
    ["--emit=mir"],
    ["--check", "--diagnostics=json"],
]
OBJECTS = [["--emit=obj", "-O2"]]

# The miscompiling compiler of the negative controls: subtraction becomes addition.
SABOTAGE = ("lower.anv", "        chosen: u32 = mir.OP_ISUB\n", "        chosen: u32 = mir.OP_IADD\n")


class Failure(Exception):
    pass


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()[:16]


def without_link_time(data):
    """A Windows executable's bytes with TimeDateStamp, in its COFF header, zeroed.

    Nothing else is excused. An ELF build ID is a hash of the contents, so it differs
    only when something else does too.
    """
    if data[:2] != b"MZ":
        return data
    header = struct.unpack_from("<I", data, 0x3C)[0]
    if data[header:header + 4] != b"PE\0\0":
        return data
    return data[:header + 8] + bytes(4) + data[header + 12:]


def difference(want, got):
    """None if the byte strings are equal, or where they first differ."""
    if want == got:
        return None
    first = next((i for i, (w, g) in enumerate(zip(want, got)) if w != g),
                 min(len(want), len(got)))
    count = sum(w != g for w, g in zip(want, got))
    where = f"first at byte {first}, {count} byte(s) in all, sizes {len(want)} and {len(got)}"
    line = want.count(b"\n", 0, first)
    if b"\0" not in want + got:
        shown = [(side.split(b"\n") + [b"<end>"] * (line + 1))[line] for side in (want, got)]
        where += f"\n    line {line + 1}: {shown[0]!r:.200}\n    {'':{len(str(line)) + 5}} {shown[1]!r:.200}"
    return where


class Bootstrap:
    def __init__(self, stage0, root, workdir):
        self.stage0 = stage0
        self.root = root
        self.workdir = workdir
        system = {"win32": "windows", "darwin": "macos"}.get(sys.platform, "posix")
        platform = root / "self-host" / "platform" / system
        # Always ';', on every system. The stages do not live beside stdlib/.
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("ANVIL_")}
        self.env["ANVIL_PATH"] = f"{platform};{root / 'stdlib'}"
        self.env["ANVIL_BACKEND"] = str(stage0)
        self.alone = dict(self.env, ANVIL_BACKEND=str(workdir / "no code generator"))

    def run(self, compiler, *args, cwd=None, env=None):
        return subprocess.run([str(compiler), *map(str, args)], capture_output=True,
                              cwd=cwd or self.root, env=env or self.env, timeout=300)

    def must(self, what, compiler, *args, **kwargs):
        done = self.run(compiler, *args, **kwargs)
        if done.returncode != 0:
            raise Failure(f"{what}: exit code {done.returncode}\n"
                          + (done.stdout + done.stderr).decode(errors="replace")[:3000])
        return done

    def build(self, compiler, level, directory, source=None):
        """Builds the self-hosted compiler; its object file stays beside it."""
        directory.mkdir(parents=True)
        out = directory / ("anvilc" + SUFFIX)
        self.must(f"building {directory.name} at {level}", compiler, level, "--keep-temps",
                  source or self.root / "self-host" / "main.anv", "-o", out)
        return out

    def identifies(self, compiler):
        return b"self-hosted front end" in self.must("--version", compiler, "--version").stdout

    def mir(self, compiler, env):
        source = self.root / "self-host" / "main.anv"
        return self.must("writing MIR", compiler, "--emit=mir", source, env=env).stdout

    def chain(self, level):
        """Builds Stages 1 to 3 at one level. Gives their paths and what is wrong."""
        problems = []
        lines = []
        base = self.workdir / level[1:]
        stages = [self.stage0]
        for number in (1, 2, 3):
            stages.append(self.build(stages[-1], level, base / f"stage{number}"))
            lines.append(f"  stage {number} {level}: built by stage {number - 1}, "
                         f"{stages[-1].stat().st_size} bytes, "
                         f"object {digest(stages[-1].with_suffix('.o'))}")

        want_mir = self.mir(self.stage0, self.env)
        for number, stage in enumerate(stages[1:], 1):
            name = f"{level} stage {number}"
            if not self.identifies(stage):
                problems.append(f"{name} does not identify as self-hosted")
            got = self.mir(stage, self.alone)
            wrong = difference(want_mir, got)
            if wrong:
                problems.append(f"{name}: MIR unlike Stage 0's, {wrong}")
            if level != "-O0" or number == 3:  # Stage 3 builds nothing here
                continue
            text = base / f"stage{number}.mir"
            text.write_bytes(got)
            again = base / f"stage{number}.o"
            self.must("generating code by hand", self.stage0, "--from-mir", text, level,
                      "--emit=obj", "-o", again)
            wrong = difference(again.read_bytes(),
                               stages[number + 1].with_suffix(".o").read_bytes())
            if wrong:
                problems.append(f"{name} did not build stage {number + 1} from its own MIR, {wrong}")

        for number in (2, 3):
            problems += self.compare_builds(f"{level} stage {number}", stages[1], stages[number])
        lines.append(f"  stages 0-3 {level}: MIR of the compiler {hashlib.sha256(want_mir).hexdigest()[:16]}, "
                     f"{len(want_mir)} bytes")
        return stages, problems, lines

    def compare_builds(self, name, first, later):
        problems = []
        wrong = difference(first.with_suffix(".o").read_bytes(), later.with_suffix(".o").read_bytes())
        if wrong:
            problems.append(f"{name}: object file unlike Stage 1's, {wrong}")
        return problems + self.compare_binaries(name, first, later)

    def compare_binaries(self, name, first, later):
        wrong = difference(without_link_time(first.read_bytes()),
                           without_link_time(later.read_bytes()))
        return [f"{name}: executable unlike Stage 1's, {wrong}"] if wrong else []

    def behaviour(self, compilers, sources):
        """Runs every compiler on every source; the first one is the reference."""
        jobs = []
        for number, source in enumerate(sources):
            # The compiler's own objects are compared by chain().
            own = self.root / "self-host" in source.parents
            for flags in DUMPS + ([] if own else OBJECTS):
                jobs.append((number, source, flags))

        def one(job):
            number, source, flags = job
            results = []
            for name, compiler in compilers.items():
                directory = self.workdir / "behaviour" / name
                out = f"{number}{''.join(flags)}.o"
                extra = ["-o", out] if flags in OBJECTS else []
                done = self.run(compiler, *flags, source, *extra, cwd=directory)
                written = directory / out
                results.append((done.returncode, done.stdout, done.stderr,
                                written.read_bytes() if written.exists() else b""))
            for name, got in list(zip(compilers, results))[1:]:
                for label, w, g in zip(("exit code", "stdout", "stderr", "output file"), results[0], got):
                    wrong = difference(w, g) if label != "exit code" else (w != g and f"{w} and {g}")
                    if wrong:
                        return (f"{source.relative_to(self.root)} {' '.join(flags)}: "
                                f"{label} of {name} differs, {wrong}")
            return None

        for name in compilers:
            (self.workdir / "behaviour" / name).mkdir(parents=True, exist_ok=True)
        with concurrent.futures.ThreadPoolExecutor(4) as pool:
            return len(jobs), [p for p in pool.map(one, jobs) if p]

    def controls(self, stages):
        """Each of these must be caught. Gives the ones that were not."""
        missed = []
        base = self.workdir / "controls"

        # A compiler that miscompiles. Stage 0 builds it correctly, so it runs.
        shutil.copytree(self.root / "self-host", base / "self-host")
        file, right, wrong = SABOTAGE
        target = base / "self-host" / file
        text = target.read_bytes().decode().replace("\r\n", "\n")
        if text.count(right) != 1:
            raise Failure(f"{file} no longer has the line that the negative control changes")
        target.write_bytes(text.replace(right, wrong).encode())
        bad = self.build(self.stage0, "-O0", base / "stage1", base / "self-host" / "main.anv")
        if not difference(self.mir(self.stage0, self.env), self.mir(bad, self.alone)):
            missed.append("a compiler that adds instead of subtracting gives the right MIR")
        sample = [self.root / "tests" / "golden" / "hello_arith.anv",
                  self.root / "stdlib" / "std" / "io.anv"]
        if not self.behaviour({"stage1": stages[1], "miscompiling": bad}, sample)[1]:
            missed.append("a compiler that adds instead of subtracting behaves like Stage 1")

        # One instruction of Stage 2 changed.
        mir = self.mir(stages[1], self.alone).decode()
        changed, count = re.subn(r"= isub\.", "= iadd.", mir, count=1)
        if count != 1:
            raise Failure("the compiler's MIR has no subtraction for the negative control to change")
        (base / "stage2").mkdir()
        (base / "stage2" / "changed.mir").write_bytes(changed.encode())
        altered = base / "stage2" / ("anvilc" + SUFFIX)
        self.must("building an altered Stage 2", self.stage0, "--from-mir", "-O0", "--keep-temps",
                  base / "stage2" / "changed.mir", "-o", altered)
        if len(self.compare_builds("altered", stages[1], altered)) != 2:
            missed.append("a Stage 2 with one instruction changed has the same object or binary")

        # One byte of the executable changed, in the middle.
        data = bytearray(stages[2].read_bytes())
        data[len(data) // 2] ^= 1
        flipped = base / "flipped"
        flipped.write_bytes(data)
        if not self.compare_binaries("flipped", stages[1], flipped):
            missed.append("an executable with one byte changed counts as identical")

        if self.identifies(self.stage0):
            missed.append("Stage 0 passes for a self-hosted compiler")
        return missed


def main():
    here = pathlib.Path(__file__).resolve()
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=here.parents[2])
    parser.add_argument("--anvilc", help="Stage 0; default: build/compiler/anvilc")
    parser.add_argument("--stage1", help="the build's own Stage 1, to be compared with this one")
    parser.add_argument("--workdir", help="default: build/bootstrap")
    parser.add_argument("--install")
    args = parser.parse_args()

    root = pathlib.Path(args.root).resolve()
    stage0 = pathlib.Path(args.anvilc or root / "build" / "compiler" / ("anvilc" + SUFFIX)).resolve()
    workdir = pathlib.Path(args.workdir or root / "build" / "bootstrap").resolve()
    if workdir.exists():
        shutil.rmtree(workdir)
    workdir.mkdir(parents=True)
    # A Stage 2 from an earlier run must not outlive a failure of this one.
    if args.install:
        pathlib.Path(args.install).unlink(missing_ok=True)

    boot = Bootstrap(stage0, root, workdir)
    problems = []
    try:
        print(f"  stage 0: {stage0} (C++); it generates the code for every stage")
        with concurrent.futures.ThreadPoolExecutor(len(LEVELS)) as pool:
            built = dict(zip(LEVELS, pool.map(boot.chain, LEVELS)))
        for _, wrong, lines in built.values():
            problems += wrong
            print("\n".join(lines))
        plain, optimized = built["-O0"][0], built["-O2"][0]
        if args.stage1:
            problems += boot.compare_binaries("the build's Stage 1", optimized[1],
                                              pathlib.Path(args.stage1).resolve())

        sources = sorted(p for d in SEARCH_DIRS for p in (root / d).rglob("*.anv"))
        runs, wrong = boot.behaviour({"stage1": optimized[1], "stage2": plain[2]}, sources)
        problems += wrong
        problems += [f"negative control: {m}" for m in boot.controls(plain)]
    except Failure as failure:
        problems.append(str(failure))

    if problems:
        print(f"FAIL: {len(problems)} problem(s):\n", file=sys.stderr)
        for problem in problems[:20]:
            print(problem, file=sys.stderr)
        return 1
    if args.install:
        shutil.copy2(optimized[2], args.install)
    print(f"bootstrap OK: at {' and '.join(LEVELS)}, stages 0-3 give identical MIR and stages 1-3 "
          "are identical objects and executables"
          f"{' (apart from the link time)' if WINDOWS else ''}; stage 1 and stage 2 behave the same "
          f"in {runs} runs over {len(sources)} files; the negative controls are caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
