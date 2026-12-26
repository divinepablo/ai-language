#!/usr/bin/env python3
"""What helps when a program goes wrong: located panics from --checks builds, and debug
info that gdb or lldb can use.

Usage: debug_test.py --anvilc <path> --workdir <dir>
"""

import argparse
import pathlib
import re
import shutil
import subprocess
import sys

SUFFIX = ".exe" if sys.platform == "win32" else ""

PROGRAM = """module sample

use std.io
use std.panic

Point :: struct {
    x: i32
    next: ^Point
}

Shape :: choice {
    Rect(w: i32, h: i32)
    Empty
}

counter: i32 = 5

sum :: fn(values: []i32, n: i32) -> i32 {
    total := 0
    for i in 0..n {
        total += values[i]                    # line 21
    }
    return total
}

show :: fn(p: Point, s: Shape) -> i32 {
    name: str = "anvil"
    total := p.x
    if total == 1 {
        total := 99
        counter += total                      # line 31
    }
    return total                              # line 33
}

main :: fn(argc: i32, argv: ^^u8) -> i32 {
    a: [3]i32
    p := Point{ x: 1 }
    s: []i32
    s.ptr = &a[0]
    s.len = 3
    end := &a[3]                              # a valid end pointer
    a[2] = show(p, Shape.Rect(3, 4))
    io.print("before ")
    argc -= 1
    if argc == 1 {
        return sum(s, 4)                      # line 47
    }
    if argc == 2 {
        return p.next^.x                      # line 50
    }
    if argc == 3 {
        return 7 / (argc - 3)                 # line 53
    }
    if argc == 4 {
        return a[argc - 5]                    # line 56
    }
    if argc == 5 {
        f: fn(i32) -> i32
        return f(3)                           # line 60
    }
    if argc == 6 {
        wild := cast(^i32, cast(usize, 64))
        return wild^                          # line 64
    }
    if argc == 7 {
        panic.assert(argc == 0, "argc is zero")  # line 67
    }
    return sum(s, 3)
}
"""

# Per number of arguments: the message, and the lines of the trace.
PANICS = {
    1: ("index 3 is out of bounds; the length is 3", ["sample.sum (@:21:18)", "main (@:47:16)"]),
    2: ("null pointer used", ["main (@:50:16)"]),
    3: ("division by zero", ["main (@:53:18)"]),
    4: ("index -1 is out of bounds; the length is 3", ["main (@:56:16)"]),
    5: ("null pointer used", ["main (@:60:16)"]),
    6: ("invalid memory access", ["main (@:64:9)"]),
    7: ("argc is zero", ["main (@:67:9)"]),
}


def check(condition: bool, message: str) -> None:
    if not condition:
        sys.exit(f"FAIL: {message}")


def run(*command: str) -> subprocess.CompletedProcess:
    return subprocess.run(command, capture_output=True, text=True, timeout=60)


def compile_to(anvilc: str, source: pathlib.Path, output: pathlib.Path, *flags: str) -> None:
    result = run(anvilc, str(source), "-o", str(output), *flags)
    check(result.returncode == 0, f"{flags}: {result.stderr}")


def test_panics(anvilc: str, source: pathlib.Path, work: pathlib.Path) -> None:
    for flags in (["--checks"], ["--checks", "-O2"], ["--checks", "-g"]):
        exe = work / ("checked" + SUFFIX)
        compile_to(anvilc, source, exe, *flags)
        ok = run(str(exe))
        check((ok.returncode, ok.stdout, ok.stderr) == (1, "before ", ""),
              f"{flags}: a correct run changed: {ok}")
        for count, (message, frames) in PANICS.items():
            result = run(str(exe), *["x"] * count)
            check(result.returncode != 0, f"{flags}: panic {count} exits with 0")
            check(result.stdout == "before ", f"{flags}: output before the panic was lost")
            lines = result.stderr.splitlines()
            check(lines[0] == f"panic: {message}", f"{flags} {count}: {result.stderr}")
            expected = [f"  at {frame}".replace("@", str(source)) for frame in frames]
            check(lines[1:] == expected,
                  f"{flags} {count}: want {expected}\n{result.stderr}")

    # Recursion is summarized rather than printed thousands of times.
    deep = work / "deep.anv"
    deep.write_text("module deep\n\ndown :: fn(n: i32) -> i32 {\n    if n == 0 {\n"
                    "        return 1 / n\n    }\n    return down(n - 1)\n}\n\n"
                    "main :: fn() -> i32 {\n    return down(300)\n}\n")
    exe = work / ("deep" + SUFFIX)
    compile_to(anvilc, deep, exe, "--checks")
    lines = run(str(exe)).stderr.splitlines()
    check(len(lines) == 4 and lines[2].endswith("(%s:7:12) and 299 more times" % deep),
          f"recursion: {lines}")

    # For wasm, whoever runs the module supplies what std.panic needs (tool.playground).
    compile_to(anvilc, source, work / "panic.o", "--checks", "--emit=obj",
               "--target=wasm32-unknown-unknown")


def without_positions(mir: str) -> str:
    lines = [line for line in mir.splitlines(True) if not line.startswith("file f")]
    return "".join(line if line.startswith("str s") else re.sub(r" !.*", "", line)
                   for line in lines)


def test_frames_are_complete_when_published(anvilc: str, source: pathlib.Path) -> None:
    """Or a stack overflow between the two makes the signal handler crash as well."""
    lines = run(anvilc, "--emit=llvm-ir", "--checks", str(source)).stdout.splitlines()
    stores = [i for i, line in enumerate(lines) if line.endswith(", ptr @std.panic.top, align 8")
              and line.lstrip().startswith("store")]
    check(bool(stores), "no store to std.panic.top")
    for i in stores:
        check('fence syncscope("singlethread") release' in lines[i - 1],
              f"nothing keeps the frame before the store: {lines[i - 1]}")


def test_plain_output_is_unchanged(anvilc: str, source: pathlib.Path) -> None:
    """Without the flags, no trace of them: the MIR text is what Stage 1 is compared to."""
    text = run(anvilc, "--emit=mir", str(source)).stdout
    check("panic.frame" not in text and "index_failed" not in run(
        anvilc, "--emit=mir", str(source.parent / "deep.anv")).stdout, "checks leaked")
    # -g adds where things are and nothing else (D-0044).
    located = run(anvilc, "--emit=mir", "-g", str(source)).stdout
    check(" !f1:" in located, "-g puts no positions in MIR")
    check(text == without_positions(located), "-g changes MIR")
    check("!dbg" not in run(anvilc, "--emit=llvm-ir", str(source)).stdout, "debug info leaked")


def works(debugger: str) -> bool:
    """Being installed is not enough. On Windows, gdb reads DWARF and not the CodeView that
    Anvil writes there, and lldb needs one exact Python version: without it, it fails or
    waits forever on a message box."""
    if shutil.which(debugger) is None or (debugger == "gdb" and sys.platform == "win32"):
        return False
    try:
        return subprocess.run([debugger, "--version"], capture_output=True,
                              timeout=20).returncode == 0
    except subprocess.TimeoutExpired:
        return False


def test_debugger(anvilc: str, source: pathlib.Path, work: pathlib.Path) -> None:
    exe = work / ("debug" + SUFFIX)
    compile_to(anvilc, source, exe, "-g")
    if works("gdb"):
        output = run("gdb", "-nx", "-batch", "-ex", "break main", "-ex", "run", "-ex", "next",
                     "-ex", "next", "-ex", "print p.x", "-ex", f"break {source.name}:31",
                     "-ex", "continue", "-ex", "info args", "-ex", "print total",
                     "-ex", "print name", "-ex", "print counter", "-ex", "print s.as.Rect.h",
                     "-ex", "up", "-ex", "print a", str(exe)).stdout
        for expected in ("sample.anv:38", "$1 = 1", "sample.show (p=..., s=...)",
                         "case = Rect", "$2 = 99", '"anvil", len = 5}', "$4 = 5", "$5 = 4",
                         "$6 = {0, 0, 0}"):
            check(expected in output, f"gdb output lacks {expected!r}:\n{output}")
        print("ok: gdb")
    elif works("lldb"):
        output = run("lldb", "-b", "-o", "b main", "-o", "run", "-o", "next", "-o", "next",
                     "-o", "frame variable p", "-o", f"b {source.name}:31", "-o", "continue",
                     "-o", "frame variable total name", str(exe)).stdout
        for expected in ("sample.anv:38", "x = 1", "sample.anv:31", "total = 99", "len = 5"):
            check(expected in output, f"lldb output lacks {expected!r}:\n{output}")
        print("ok: lldb")
    else:
        ir = run(anvilc, "--emit=llvm-ir", "-g", str(source)).stdout
        check('DILocalVariable(name: "total"' in ir, "no debug info in the IR")
        print("ok: debug info (no working debugger here to try it with)")

    # The other debug formats and the optimizer have to accept the same description.
    for flags in (["-O2"], ["--target=x86_64-pc-windows-msvc"], ["--target=aarch64-apple-darwin"],
                  ["--target=wasm32-unknown-unknown"]):
        compile_to(anvilc, source, work / "other.o", "-g", "--emit=obj", *flags)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvilc", required=True)
    parser.add_argument("--workdir", required=True)
    args = parser.parse_args()
    work = pathlib.Path(args.workdir).resolve()
    work.mkdir(parents=True, exist_ok=True)
    source = work / "sample.anv"
    source.write_text(PROGRAM, encoding="utf-8", newline="\n")
    test_panics(args.anvilc, source, work)
    print("ok: panics")
    test_frames_are_complete_when_published(args.anvilc, source)
    test_plain_output_is_unchanged(args.anvilc, source)
    test_debugger(args.anvilc, source, work)
    return 0


if __name__ == "__main__":
    sys.exit(main())
