#!/usr/bin/env python3
"""Drives `anvil repl` through its standard input.

Usage: repl_test.py --anvil <path> --workdir <dir>
"""

import argparse
import os
import pathlib
import subprocess
import sys

# Each entry with exactly what it prints.
SESSION = [
    ("1 + 2", "3  # i32"),
    ("x := 40", ""),
    ("x += 2; x", "42  # i32"),
    ("x := cast(i64, x) * 2", ""),  # the initializer sees the variable it replaces
    ("x", "84  # i64"),
    ("3.5 / 2", "1.75  # f64"),
    ("use std.io", ""),
    ('io.println("hi")', "hi"),
    ("for i in 0..3 {\n    io.print_i32(i)\n}", "012"),
    ("io.newline()", "\n"),
    ('"a\\n\\"b\\""', '"a\\n\\"b\\""  # str'),
    # Replacing a function also changes the ones that call it.
    ("step :: fn(n: i32) -> i32 {\n    return n + 1\n}", ""),
    ("twice :: fn(n: i32) -> i32 { return step(step(n)) }", ""),
    ("twice(1)", "3  # i32"),
    ("step :: fn(n: i32) -> i32 { return n * 10 }", ""),
    ("twice(1)", "100  # i32"),
    # Values of every shape.
    ("P :: struct {\n    small: i8\n    wide: f64\n    flag: bool\n}", ""),
    ("p := P{ small: 1, wide: 2 }", ""),
    ("p", "P{ small: 1, wide: 2.0, flag: false }  # P"),
    ("S :: choice {\n    One(a: i8, b: P)\n    Two\n}", ""),
    ("S.One(3, p)", "S.One(3, P{ small: 1, wide: 2.0, flag: false })  # S"),
    ("S.Two", "S.Two  # S"),
    ("a: [3]u16", ""),
    ("a[1] = 7", ""),
    ("a", "[0, 7, 0]  # [3]u16"),
    ("io.ReadResult.Err(3)", "ReadResult.Err(3)  # io.ReadResult"),
    # Errors and crashes leave the session usable.
    ("a[9]", "panic: index 9 is out of bounds; the length is 3\n  at *"),
    ("cast(^i32, cast(usize, 99))^", "panic: invalid memory access\n  at *"),
    ("down :: fn(n: i32) -> i32 { return down(n + 1) + 1 }", ""),
    ("down(0)", "panic: out of stack, probably by endless recursion\n  at *\n  at *"),
    ("a", "[0, 7, 0]  # [3]u16"),
    ("y := nope", "error[E0200]: undeclared identifier 'nope'\n    y := nope\n         ^~~~"),
    ("1 +", "error[E0100]: expected expression, found the end of the entry"),
    ("nosuch :: extern fn() -> i32", ""),
    ("nosuch()", "error: Symbols not found: [ nosuch ]"),
    ("use nope", "error[E0500]: *\n    use nope\n    ^*"),
    # A type that changes takes its variables along.
    ("P :: struct {\n    only: i32\n}", "'p' is gone, because 'P' changed"),
    ("P{ only: 5 }", "P{ only: 5 }  # P"),
    ("abs :: extern fn(n: i32) -> i32", ""),
    ("pub half :: fn(n: i32) -> i32 { return n / 2 }", ""),
    ("half(8)", "4  # i32"),
    ("abs(-4)", "4  # i32"),
    (":type abs(3)", "i32"),
    (":bogus", "error: unknown command; ':help' lists them"),
]


def matches(got: str, want: str) -> bool:
    got_lines, want_lines = got.splitlines(), want.splitlines()
    return len(got_lines) == len(want_lines) and all(
        g.startswith(w[:-1]) if w.endswith("*") else g == w
        for g, w in zip(got_lines, want_lines))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvil", required=True)
    parser.add_argument("--workdir", required=True)
    args = parser.parse_args()
    work = pathlib.Path(args.workdir)
    (work / "src").mkdir(parents=True, exist_ok=True)
    (work / "anvil.toml").write_text('[package]\nname = "demo"\n')
    (work / "src/main.anv").write_text("module main\n\nmain :: fn() {\n}\n")
    (work / "src/shapes.anv").write_text("module shapes\n\npub side :: fn() -> i32 {\n    return 9\n}\n")

    def repl(text: str, **env: str) -> subprocess.CompletedProcess:
        return subprocess.run([args.anvil, "repl"], input=text, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True, cwd=work, timeout=60,
                              env={**os.environ, **env})

    # A marker after each entry tells whose output is whose.
    session = [("use std.io", ""), *SESSION]
    result = repl("".join(f'{entry}\nio.println("--{i}")\n'
                          for i, (entry, _) in enumerate(session)))
    rest = result.stdout
    for i, (entry, want) in enumerate(session):
        got, found, rest = rest.partition(f"--{i}\n")
        if not found or not matches(got, want):
            sys.exit(f"FAIL: {entry!r}\n--- got ---\n{got}\n--- want ---\n{want}")
    if result.returncode != 1:
        sys.exit(f"FAIL: failed entries should give exit code 1, got {result.returncode}")

    result = repl("use shapes\nshapes.side()\n:list\n")
    if (result.returncode, result.stdout) != (0, "9  # i32\nuse shapes\n"):
        sys.exit(f"FAIL: modules of the project: {result}")
    # The stack can run out at any instruction, depending on where it starts, and a larger
    # environment moves that.
    for shift in range(24):
        result = repl("down :: fn(n: i32) -> i32 { return down(n + 1) + 1 }\ndown(0)\n",
                      ANVIL_TEST_SHIFT="x" * 16 * shift)
        if not result.stdout.startswith("panic: out of stack"):
            sys.exit(f"FAIL: stack overflow, shift {shift}: {result}")
    result = repl("f :: fn() {\n")
    if result.returncode != 1 or "unfinished" not in result.stdout:
        sys.exit(f"FAIL: unfinished input: {result}")
    print(f"ok: {len(session)} entries")
    return 0


if __name__ == "__main__":
    sys.exit(main())
