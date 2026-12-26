#!/usr/bin/env python3
"""The Stage 1 driver: what the shared suite cannot see from outside.

The golden, docs and cross tests run against Stage 1 unchanged, and would pass
just as well if the binary were Stage 0 or quietly called Stage 0's front end.
This test pins down that it does neither, and covers the driver itself:

  1. **Identity.** The binary says it is Stage 1. The same check is applied to
     Stage 0's binary and must fail there.
  2. **The seam.** With a stub in place of the code generator, the only thing
     Stage 1 ever passes on is MIR text: never a source file, never --check.
     Arguments survive intact, exit codes come back, temporary files are gone.
     Front-end work succeeds with no code generator at all.
  3. **Parity.** For a table of command lines - usage errors, unreadable inputs,
     every --emit, link failures - the exit code, stdout, stderr and the files
     left behind are the same as Stage 0's. The example programs of
     `anvilc explain` give the codes they are examples of.
  4. **Negative control.** The golden runner reports failure when Stage 1's code
     generator is broken, so a passing golden test depends on it working.

Usage: stage1_driver_test.py --anvilc <stage0> --stage1 <stage1> --root <repo>
                             --workdir <dir>
"""

import argparse
import concurrent.futures
import os
import pathlib
import re
import shutil
import subprocess
import sys

SUFFIX = ".exe" if sys.platform == "win32" else ""

# Prints its arguments and the first line of the MIR it is given, and exits with
# the code in ANVIL_STUB_EXIT (a single digit).
STUB = """module main
use std.io
use std.buf

getenv :: extern fn(name: ^u8) -> ^u8

show :: fn(p: ^u8, stop: u8) {
    i := cast(usize, 0)
    while p[i] != 0 && p[i] != stop {
        io.putchar(cast(i32, p[i]))
        i += 1
    }
    io.newline()
}

main :: fn(argc: i32, argv: ^^u8) -> i32 {
    i := 1
    while i < argc {
        io.print("arg:")
        show(argv[i], 0)
        i += 1
    }
    if argc > 2 {
        f := io.fopen(argv[2], "rb")
        if cast(usize, f) != 0 {
            line: [64]u8
            io.fread(&line[0], 1, 63, f)
            io.fclose(f)
            io.print("mir:")
            show(&line[0], 10)
        }
    }
    code := getenv("ANVIL_STUB_EXIT")
    if cast(usize, code) == 0 {
        return 0
    }
    return cast(i32, code[0]) - 48
}
"""

OK = """module main
use std.io
main :: fn() -> i32 {
    io.println("hi")
    return 7
}
"""
BAD = "module main\nmain :: fn() -> i32 {\n    return tru\n}\n"

PARITY = [
    [],
    ["-h"],
    ["--help", "--nope"],
    ["--nope"],
    ["-O4", "ok.anv"],
    ["-o"],
    ["-Xlink"],
    ["ok.anv", "bad.anv"],
    ["--emit=nope", "ok.anv"],
    ["--diagnostics=xml", "ok.anv"],
    ["--print-targets"],
    ["explain"],
    ["explain", "E0202"],
    ["explain", "e0202"],
    ["explain", "E9999"],
    ["explain", "E0202", "E0303"],
    ["--check", "explain"],
    ["missing.anv"],
    ["--check", "missing.anv"],
    ["--emit=tokens", "missing.anv"],
    ["--diagnostics=json", "missing.anv"],
    ["--from-mir", "missing.mir"],
    ["--from-mir", "ok.anv"],
    ["--check", "ok.anv"],
    ["--check", "--emit=tokens", "bad.anv"],
    ["--check", "--diagnostics=json", "ok.anv"],
    ["bad.anv"],
    ["bad.anv", "--diagnostics=json"],
    ["--emit=tokens", "bad.anv"],
    ["--emit=ast", "ok.anv"],
    ["--emit=ast", "bad.anv"],
    ["--emit=types", "bad.anv"],
    ["--emit=types", "ok.anv", "-o", "types out.txt"],
    ["--emit=mir", "ok.anv"],
    ["--emit=mir", "ok.anv", "-o", "no/such/dir/x"],
    ["--emit=mir", "--diagnostics=json", "ok.anv", "-o", "x.mir"],
    ["--emit=asm", "ok.anv"],
    ["--emit=obj", "sub dir/with.dots.anv"],
    ["--emit=obj", "ok.anv", "-o", "no/such/dir/x.o"],
    ["--emit=llvm-ir", "-O2", "ok.anv"],
    ["--emit=llvm-ir", "ok.anv", "-o", "ok.ll"],
    ["--emit=asm", "--target=wasm32-unknown-unknown", "ok.anv", "-o", "w.s"],
    ["--emit=obj", "--target=nonsense-triple", "ok.anv"],
    ["ok.anv"],
    ["ok.anv", "-O3", "-o", "sub dir/out"],
    ["ok.anv", "--diagnostics=json"],
    ["ok.anv", "--keep-temps"],
    ["ok.anv", "-g"],
    ["ok.anv", "-g", "--checks", "--keep-temps"],
    ["-g", "--emit=mir", "ok.anv"],
    ["-g", "--emit=llvm-ir", "ok.anv"],
    ["-g", "--from-mir", "missing.mir"],
    ["--checks", "--emit=mir", "ok.anv"],
    ["--checks", "--emit=ast", "ok.anv"],
    ["--checks", "--emit=types", "ok.anv"],
    ["--checks", "--emit=tokens", "ok.anv"],
    ["--checks", "--check", "ok.anv"],
    ["--checks", "bad.anv"],
    ["--checks", "--from-mir", "ok.anv"],
    ["--from-mir", "--checks"],
    ["--checks", "--emit=mir", "own runtime/main.anv"],
    ["--checks", "own runtime/main.anv", "--diagnostics=json"],
    ["ok.anv", "-Xlink", "no such input.o"],
    ["ok.anv", "-Xlink", "no such input.o", "--diagnostics=json"],
]


def run(command, cwd, env):
    return subprocess.run(command, capture_output=True, cwd=cwd, env=env, timeout=120)


def is_stage1(compiler, cwd, env):
    done = run([compiler, "--version"], cwd, env)
    return done.returncode == 0 and b"stage 1, self-hosted front end" in done.stdout


def make_inputs(directory):
    (directory / "sub dir").mkdir(parents=True)
    # A program with a std.panic in the way of the real one, and not even called that.
    (directory / "own runtime" / "std").mkdir(parents=True)
    (directory / "own runtime" / "main.anv").write_text(OK, encoding="utf-8", newline="\n")
    (directory / "own runtime" / "std" / "panic.anv").write_text(
        "module other\n", encoding="utf-8", newline="\n")
    (directory / "ok.anv").write_text(OK, encoding="utf-8", newline="\n")
    (directory / "bad.anv").write_text(BAD, encoding="utf-8", newline="\n")
    (directory / "sub dir" / "with.dots.anv").write_text(OK, encoding="utf-8", newline="\n")


def tree(directory):
    return sorted(str(p.relative_to(directory)) for p in directory.rglob("*"))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvilc", required=True)
    parser.add_argument("--stage1", required=True)
    parser.add_argument("--root", required=True)
    parser.add_argument("--workdir", required=True)
    args = parser.parse_args()

    stage0 = str(pathlib.Path(args.anvilc).resolve())
    stage1 = str(pathlib.Path(args.stage1).resolve())
    root = pathlib.Path(args.root).resolve()
    workdir = pathlib.Path(args.workdir).resolve()
    if workdir.exists():
        shutil.rmtree(workdir)
    make_inputs(workdir)
    temp = workdir / "temp files"
    temp.mkdir()

    env = {k: v for k, v in os.environ.items() if not k.startswith("ANVIL_STAGE1")}
    env.pop("ANVIL_BACKEND", None)
    env.update(TMP=str(temp), TEMP=str(temp), TMPDIR=str(temp))
    problems = []

    def check(condition, message, done=None):
        if not condition:
            if done is not None:
                message += f"\n  exit {done.returncode}\n  {done.stdout!r}\n  {done.stderr!r}"
            problems.append(message)

    # --- 1. identity ----------------------------------------------------
    check(is_stage1(stage1, workdir, env), "the Stage 1 binary does not identify as Stage 1")
    check(not is_stage1(stage0, workdir, env), "the identity check accepts Stage 0's binary")

    # --- 2. the seam ----------------------------------------------------
    (workdir / "stub.anv").write_text(STUB, encoding="utf-8", newline="\n")
    stub = workdir / ("the stub" + SUFFIX)
    built = run([stage0, "stub.anv", "-o", str(stub)], workdir, env)
    check(built.returncode == 0, "could not build the stub", built)
    stubbed = dict(env, ANVIL_BACKEND=str(stub))

    tricky = ['a b', 'say "hi"', "back\\slash\\", 'end\\"', "", "%PATH%", "a&b|c>d"]
    command = [stage1, "ok.anv", "-o", "my out", "-g", "-O2", "--target=some-triple", "--keep-temps"]
    for extra in tricky:
        command += ["-Xlink", extra]
    for code in (0, 3):
        done = run(command, workdir, dict(stubbed, ANVIL_STUB_EXIT=str(code)))
        lines = done.stdout.decode().replace("\r\n", "\n").split("\n")
        got = [line[4:] for line in lines if line.startswith("arg:")]
        want = ["-o", "my out", "--target=some-triple", "-O2", "-g", "--keep-temps"]
        for extra in tricky:
            want += ["-Xlink", extra]
        check(done.returncode == code, f"the code generator's exit code {code} was lost", done)
        check(got[:1] == ["--from-mir"] and got[2:] == want, "arguments were changed", done)
        check(any(line.startswith("mir:module") for line in lines),
              "the code generator was not given MIR text", done)
        check(len(got) > 1 and pathlib.Path(got[1]).parent == temp,
              "the MIR was not in the temporary directory", done)
        check(not list(temp.iterdir()), f"temporary files left after exit {code}")

    nowhere = dict(env, ANVIL_BACKEND=str(workdir / "not there"))
    for emit in ("tokens", "ast", "types", "mir"):
        done = run([stage1, f"--emit={emit}", "ok.anv"], workdir, nowhere)
        check(done.returncode == 0 and done.stdout, f"--emit={emit} needs a code generator", done)
    done = run([stage1, "--check", "bad.anv"], workdir, nowhere)
    check(done.returncode == 1 and b"'tru'" in done.stderr,
          "--check needs a code generator", done)

    for backend, text in ((nowhere["ANVIL_BACKEND"], b"not there"), (stage1, b"code generator")):
        for flags in ([], ["--diagnostics=json"]):
            done = run([stage1, "explain"], workdir, dict(env, ANVIL_BACKEND=backend))
            check(done.returncode == 1 and text in done.stderr and b"E0603" in done.stderr,
                  f"'explain' hides that the code generator {backend} is unusable", done)
            done = run([stage1, "ok.anv", *flags], workdir, dict(env, ANVIL_BACKEND=backend))
            shown = done.stdout if flags else done.stderr
            check(done.returncode == 1 and text in shown,
                  f"no error for the unusable code generator {backend}", done)
    check(not list(temp.iterdir()), "temporary files left after a failed launch")

    # --- 3. parity ------------------------------------------------------
    def parity(item):
        number, flags = item
        results = []
        for name, compiler in (("stage0", stage0), ("stage1", stage1)):
            directory = workdir / "parity" / name / f"{number:02d}"
            make_inputs(directory)
            done = run([compiler, *flags], directory, env)
            # Debug info says which directory the compiler ran in.
            stdout = re.sub(rb"(parity[/\\]+)" + name.encode(), rb"\1stage", done.stdout)
            results.append((done.returncode, stdout, done.stderr, tree(directory)))
        want, got = results
        for label, w, g in zip(("exit code", "stdout", "stderr", "files"), want, got):
            if w != g:
                return f"{flags}: {label} differs\n  stage0 {w!r:.600}\n  stage1 {g!r:.600}"
        return None

    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        problems += [p for p in pool.map(parity, enumerate(PARITY)) if p]
    check(not list(temp.iterdir()), "temporary files left after the parity runs")

    # Every code's example, checked by Stage 1's own front end.
    explained = run([sys.executable, str(root / "tests" / "driver" / "explain_test.py"),
                     "--anvilc", stage1, "--registry", str(root / "DIAGNOSTICS.md"),
                     "--workdir", str(workdir / "explain")], workdir, env)
    check(explained.returncode == 0, "the explained examples behave differently", explained)

    # --- 4. negative control --------------------------------------------
    golden = root / "tests" / "golden"
    runner = [sys.executable, str(golden / "run_golden.py"), "--anvilc", stage1]
    target = str(golden / "hello_arith.anv")
    good = run([*runner, "--workdir", str(workdir / "good"), target], workdir, env)
    check(good.returncode == 0, "the golden runner fails with a working Stage 1", good)
    broken = run([*runner, "--workdir", str(workdir / "broken"), target], workdir,
                 dict(stubbed, ANVIL_STUB_EXIT="3"))
    check(broken.returncode != 0, "the golden runner passes with a broken code generator", broken)

    if problems:
        print(f"FAIL: {len(problems)} problem(s):\n", file=sys.stderr)
        for problem in problems:
            print(problem, file=sys.stderr)
        return 1
    print(f"Stage 1 driver OK: identity, seam, {len(PARITY)} command line(s) in step with "
          "Stage 0, and the negative control")
    return 0


if __name__ == "__main__":
    sys.exit(main())
