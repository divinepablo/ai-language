#!/usr/bin/env python3
"""The bootstrap: the compiler, compiled by itself, is the same compiler.

    Stage 1   self-host/ compiled by the snapshot, an earlier version of it (D-0052)
    Stage 2   self-host/ compiled by Stage 1
    Stage 3   self-host/ compiled by Stage 2

Every stage generates code with the same C++ backend: Stages 1 to 3 write MIR text
and run `anvilc --from-mir` on it (D-0038). What this test is about is everything
before that, which from Stage 2 on is Anvil code compiled by Anvil code.

The chain is built four times, at -O0, at -O2, with --checks and with -g, and each time
this requires:

  1. **Origin.** Stages 1 to 3 identify as self-hosted, and each writes the
     compiler's MIR with no code generator to run, so no other compiler can have
     done it. Generating code from that text by hand gives the object file that the
     stage's ordinary build gave.
  2. **MIR.** All stages give byte-identical MIR for the compiler, with the checks
     or the positions in it if it was built with them.
  3. **Objects.** The object files of Stages 2 and 3 are byte-identical. Stage 1's may
     differ, because the snapshot may lower the same source in another way.
  4. **Binaries.** So are the linked compilers, apart from what a Windows executable
     records about its linking: the time, and with -g the ID and path of its .pdb file.
  5. **Behaviour.** For every .anv file in the tree and every kind of output, Stage 1
     and Stage 2 agree on exit code, stdout, stderr and the file written. Stage 1 is
     the -O2 build here and Stage 2 the -O0 one: two builds of the same level can be
     the same bytes, and would then agree whatever they did.
  6. **Negative controls.** The same checks reject a compiler that miscompiles, a
     Stage 3 with one instruction changed, a binary with one byte changed, and
     Stage 0 posing as a later stage.

By hand, after a build: python tests/bootstrap/bootstrap_test.py

Usage: bootstrap_test.py [--anvilc <the code generator>] [--snapshot <the build's>]
                         [--stage1 <the build's Stage 1>]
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
# The ways to build the chain, by the name used for each. With --checks every stage is
# itself a checked program, so a wrong index or pointer anywhere in it is noticed too.
LEVELS = {"-O0": ["-O0"], "-O2": ["-O2"], "--checks": ["-O0", "--checks"], "-g": ["-O0", "-g"]}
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


def without_link_records(data):
    """A Windows executable's bytes without what the linker says about the linking.

    That is the time, in the COFF header and in the debug directory, and with -g the ID
    and the path of the .pdb file, which lies next to the executable. For macOS see
    without_debug_map. Nothing else is excused. An ELF build ID is a hash of the contents,
    so it differs only when something else does too.
    """
    if data[:4] == b"\xcf\xfa\xed\xfe":
        return without_debug_map(data)
    if data[:2] != b"MZ":
        return data
    header = struct.unpack_from("<I", data, 0x3C)[0]
    if data[header:header + 4] != b"PE\0\0":
        return data
    data = bytearray(data)

    def clear(begin, size):
        data[begin:begin + size] = bytes(size)

    clear(header + 8, 4)
    sections, optional_size = (struct.unpack_from("<H", data, header + at)[0] for at in (6, 20))
    optional = header + 24
    is_64_bit = struct.unpack_from("<H", data, optional)[0] == 0x20B
    address, size = struct.unpack_from("<II", data, optional + (112 if is_64_bit else 96) + 6 * 8)
    for number in range(sections):
        start, length, position = struct.unpack_from(
            "<III", data, optional + optional_size + 40 * number + 12)
        if not start <= address < start + length:
            continue
        directory = address - start + position
        for entry in range(directory, directory + size, 28):
            kind, record_size, _, record = struct.unpack_from("<IIII", data, entry + 12)
            clear(entry + 4, 4)
            if kind == 2 and data[record:record + 4] == b"RSDS":  # CodeView: ID, age, path
                clear(record + 4, record_size - 4)
    return bytes(data)


def without_debug_map(data):
    """A macOS executable's bytes without where its debug info is.

    With -g the debug info stays in the object file, and the executable records that
    file's path and time. The UUID and the signature are hashes that cover the record, so
    they go with it. Without a record, nothing is excused.
    """
    data = bytearray(data)
    hashes = []
    symbols = count = strings = 0
    command = 32
    for _ in range(struct.unpack_from("<I", data, 16)[0]):
        kind, size, *words = struct.unpack_from("<IIII", data, command)
        if kind == 0x2:  # LC_SYMTAB
            symbols, count = words
            strings = struct.unpack_from("<I", data, command + 16)[0]
        elif kind == 0x1B:  # LC_UUID
            hashes.append((command + 8, 16))
        elif kind == 0x1D:  # LC_CODE_SIGNATURE
            hashes.append(tuple(words))
        command += size
    found = False
    for symbol in range(symbols, symbols + 16 * count, 16):
        name, kind = struct.unpack_from("<IB", data, symbol)
        if kind == 0x66:  # N_OSO: an object file
            found = True
            start = strings + name
            length = data.index(0, start) - start
            data[start:start + length] = bytes(length)
            data[symbol + 8:symbol + 16] = bytes(8)
    for start, length in hashes if found else []:
        data[start:start + length] = bytes(length)
    return bytes(data)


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
    def __init__(self, generator, snapshot, root, workdir):
        self.generator = generator
        self.snapshot = snapshot
        self.root = root
        self.workdir = workdir
        system = {"win32": "windows", "darwin": "macos"}.get(sys.platform, "posix")
        platform = root / "self-host" / "platform" / system
        # Always ';', on every system. The stages do not live beside stdlib/.
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("ANVIL_")}
        self.env["ANVIL_PATH"] = f"{platform};{root / 'stdlib'}"
        self.env["ANVIL_BACKEND"] = str(generator)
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
        self.must(f"building {directory.name} at {level}", compiler, *LEVELS[level], "--keep-temps",
                  source or self.root / "self-host" / "main.anv", "-o", out)
        return out

    def identifies(self, compiler):
        return b"self-hosted front end" in self.must("--version", compiler, "--version").stdout

    def mir(self, compiler, env, flags=()):
        source = self.root / "self-host" / "main.anv"
        return self.must("writing MIR", compiler, "--emit=mir", *flags, source, env=env).stdout

    def chain(self, level):
        """Builds Stages 1 to 3 at one level. Gives their paths and what is wrong."""
        problems = []
        lines = []
        base = self.workdir / level.lstrip("-")
        flags = LEVELS[level]
        stages = [self.snapshot]
        for number in (1, 2, 3):
            stages.append(self.build(stages[-1], level, base / f"stage{number}"))
            lines.append(f"  stage {number} {level}: built by {'the snapshot' if number == 1 else f'stage {number - 1}'}, "
                         f"{stages[-1].stat().st_size} bytes, "
                         f"object {digest(stages[-1].with_suffix('.o'))}")

        want_mir = self.mir(stages[1], self.alone, flags)
        for number, stage in enumerate(stages[1:], 1):
            name = f"{level} stage {number}"
            if not self.identifies(stage):
                problems.append(f"{name} does not identify as self-hosted")
            got = self.mir(stage, self.alone, flags) if number > 1 else want_mir
            wrong = difference(want_mir, got)
            if wrong:
                problems.append(f"{name}: MIR unlike Stage 1's, {wrong}")
            if level == "-O2" or number == 3:  # Stage 3 builds nothing here
                continue
            text = base / f"stage{number}.mir"
            text.write_bytes(got)
            again = base / f"stage{number}.o"
            self.must("generating code by hand", self.generator, "--from-mir", text,
                      *(flag for flag in flags if flag != "--checks"), "--emit=obj", "-o", again)
            wrong = difference(again.read_bytes(),
                               stages[number + 1].with_suffix(".o").read_bytes())
            if wrong:
                problems.append(f"{name} did not build stage {number + 1} from its own MIR, {wrong}")

        problems += self.compare_builds(f"{level} stage 3", stages[2], stages[3])
        lines.append(f"  stages 1-3 {level}: MIR of the compiler {hashlib.sha256(want_mir).hexdigest()[:16]}, "
                     f"{len(want_mir)} bytes")
        return stages, problems, lines

    def compare_builds(self, name, first, later):
        problems = []
        wrong = difference(first.with_suffix(".o").read_bytes(), later.with_suffix(".o").read_bytes())
        if wrong:
            problems.append(f"{name}: object file unlike the stage's before, {wrong}")
        return problems + self.compare_binaries(name, first, later)

    def compare_binaries(self, name, first, later):
        wrong = difference(without_link_records(first.read_bytes()),
                           without_link_records(later.read_bytes()))
        return [f"{name}: executable unlike the one before, {wrong}"] if wrong else []

    def compare_with_build(self, ours, theirs):
        """Our Stage 1 and the one the build made. Gives problems and remarks.

        The object files have to be the same. The executables need not be: anvilc links
        with the first of clang, gcc and cc on PATH, and PATH may have changed since the
        build. If only they differ, the other one still has to be this compiler.
        """
        name = "the build's Stage 1"
        theirs_object = theirs.with_suffix(".o")
        if not theirs_object.exists():
            return [f"{name} has no object file {theirs_object}; build it again"], []
        wrong = difference(ours.with_suffix(".o").read_bytes(), theirs_object.read_bytes())
        if wrong:
            return [f"{name}: object file unlike that of Stage 1 here, {wrong}"], []
        if not self.compare_binaries(name, ours, theirs):
            return [], []
        if not self.identifies(theirs):
            return [f"{name} does not identify as self-hosted"], []
        if self.mir(theirs, self.alone) != self.mir(ours, self.alone):
            return [f"{name}: its object file is Stage 1's, but the executable gives other MIR"], []
        driver = next(filter(None, map(shutil.which, ("clang", "gcc", "cc"))), "none")
        if sys.platform == "darwin":  # a signature contains the name of the file, anvilc1 there
            return [], []
        return [], [f"  note: {name} has the same object file as Stage 1 here but was linked "
                    f"differently, probably because PATH had another C compiler then; now it is {driver}"]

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

    def controls(self, stages, debug_stages):
        """Each of these must be caught. Gives the ones that were not."""
        missed = []
        base = self.workdir / "controls"

        # A compiler that miscompiles. The snapshot builds it correctly, so it runs.
        shutil.copytree(self.root / "self-host", base / "self-host")
        file, right, wrong = SABOTAGE
        target = base / "self-host" / file
        text = target.read_bytes().decode().replace("\r\n", "\n")
        if text.count(right) != 1:
            raise Failure(f"{file} no longer has the line that the negative control changes")
        target.write_bytes(text.replace(right, wrong).encode())
        bad = self.build(self.snapshot, "-O0", base / "stage1", base / "self-host" / "main.anv")
        if not difference(self.mir(stages[1], self.alone), self.mir(bad, self.alone)):
            missed.append("a compiler that adds instead of subtracting gives the right MIR")
        sample = [self.root / "tests" / "golden" / "hello_arith.anv",
                  self.root / "stdlib" / "std" / "io.anv"]
        if not self.behaviour({"stage1": stages[1], "miscompiling": bad}, sample)[1]:
            missed.append("a compiler that adds instead of subtracting behaves like Stage 1")

        # One instruction of Stage 3 changed.
        mir = self.mir(stages[1], self.alone).decode()
        changed, count = re.subn(r"= isub\.", "= iadd.", mir, count=1)
        if count != 1:
            raise Failure("the compiler's MIR has no subtraction for the negative control to change")
        (base / "stage3").mkdir()
        (base / "stage3" / "changed.mir").write_bytes(changed.encode())
        altered = base / "stage3" / ("anvilc" + SUFFIX)
        self.must("building an altered Stage 3", self.generator, "--from-mir", "-O0", "--keep-temps",
                  base / "stage3" / "changed.mir", "-o", altered)
        if len(self.compare_builds("altered", stages[2], altered)) != 2:
            missed.append("a Stage 3 with one instruction changed has the same object or binary")

        # One byte of the executable changed, in the middle.
        for chain in (stages, debug_stages):
            data = bytearray(chain[3].read_bytes())
            data[len(data) // 2] ^= 1
            flipped = base / "flipped"
            flipped.write_bytes(data)
            if not self.compare_binaries("flipped", chain[2], flipped):
                missed.append("an executable with one byte changed counts as identical")

        if self.identifies(self.generator):
            missed.append("the C++ compiler passes for a self-hosted compiler")
        return missed


def main():
    here = pathlib.Path(__file__).resolve()
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=here.parents[2])
    parser.add_argument("--anvilc", help="the C++ compiler, which generates the code; "
                        "default: build/compiler/anvilc")
    parser.add_argument("--snapshot", help="default: build/compiler/anvilc-snapshot")
    parser.add_argument("--stage1", help="the build's own Stage 1, to be compared with this one")
    parser.add_argument("--workdir", help="default: build/bootstrap")
    parser.add_argument("--install")
    args = parser.parse_args()

    root = pathlib.Path(args.root).resolve()
    built = root / "build" / "compiler"
    generator = pathlib.Path(args.anvilc or built / ("anvilc" + SUFFIX)).resolve()
    snapshot = pathlib.Path(args.snapshot or built / ("anvilc-snapshot" + SUFFIX)).resolve()
    workdir = pathlib.Path(args.workdir or root / "build" / "bootstrap").resolve()
    if workdir.exists():
        shutil.rmtree(workdir)
    workdir.mkdir(parents=True)
    # A Stage 2 from an earlier run must not outlive a failure of this one.
    if args.install:
        pathlib.Path(args.install).unlink(missing_ok=True)

    boot = Bootstrap(generator, snapshot, root, workdir)
    problems = []
    try:
        print(f"  code generator, for every stage: {generator}\n  snapshot: {snapshot}")
        with concurrent.futures.ThreadPoolExecutor(len(LEVELS)) as pool:
            built = dict(zip(LEVELS, pool.map(boot.chain, LEVELS)))
        for _, wrong, lines in built.values():
            problems += wrong
            print("\n".join(lines))
        plain, optimized = built["-O0"][0], built["-O2"][0]
        if args.stage1:
            wrong, remarks = boot.compare_with_build(optimized[1],
                                                     pathlib.Path(args.stage1).resolve())
            problems += wrong
            print("".join(remark + "\n" for remark in remarks), end="")

        sources = sorted(p for d in SEARCH_DIRS for p in (root / d).rglob("*.anv"))
        runs, wrong = boot.behaviour({"stage1": optimized[1], "stage2": plain[2]}, sources)
        problems += wrong
        problems += [f"negative control: {m}" for m in boot.controls(plain, built["-g"][0])]
    except Failure as failure:
        problems.append(str(failure))

    if problems:
        print(f"FAIL: {len(problems)} problem(s):\n", file=sys.stderr)
        for problem in problems[:20]:
            print(problem, file=sys.stderr)
        return 1
    if args.install:
        shutil.copy2(optimized[2], args.install)
    print(f"bootstrap OK: with each of {', '.join(LEVELS)}, stages 1-3 give identical MIR and stages 2-3 "
          "are identical objects and executables"
          f"{' (apart from the records of linking)' if WINDOWS else ''}; stage 1 and stage 2 behave the same "
          f"in {runs} runs over {len(sources)} files; the negative controls are caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
