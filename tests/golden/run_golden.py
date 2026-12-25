#!/usr/bin/env python3
"""Golden end-to-end test runner for Anvil.

Each test is a .anv program whose expectations live in leading comments:

    # expect-exit: 76
    # expect-stdout: hello from anvil
    # expect-stdout: second line

`expect-stdout` lines accumulate in order and must match the program's stdout
exactly (after newline normalization). `expect-exit` defaults to 0. A test may
instead assert that compilation fails:

    # expect-compile-error: undeclared identifier 'nope'

Usage: run_golden.py --anvilc <path> --workdir <dir> <test.anv>
"""

import argparse
import pathlib
import subprocess
import sys


def parse_expectations(source: str):
    expected_stdout: list[str] = []
    expected_exit = 0
    compile_errors: list[str] = []

    for raw in source.splitlines():
        line = raw.strip()
        if not line.startswith("#"):
            continue
        body = line[1:].strip()
        key, sep, value = body.partition(":")
        if not sep:
            continue
        key = key.strip().lower()
        value = value.strip()
        if key == "expect-stdout":
            expected_stdout.append(value)
        elif key == "expect-exit":
            expected_exit = int(value)
        elif key == "expect-compile-error":
            compile_errors.append(value)

    return expected_stdout, expected_exit, compile_errors


def normalize(text: str) -> str:
    return text.replace("\r\n", "\n").replace("\r", "\n")


def fail(message: str) -> int:
    print(f"FAIL: {message}", file=sys.stderr)
    return 1


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvilc", required=True)
    parser.add_argument("--workdir", required=True)
    parser.add_argument("--flags", action="append", default=[], help="extra compiler options")
    parser.add_argument("test")
    args = parser.parse_args()

    test_path = pathlib.Path(args.test).resolve()
    workdir = pathlib.Path(args.workdir).resolve()
    workdir.mkdir(parents=True, exist_ok=True)

    source = test_path.read_text(encoding="utf-8")
    expected_stdout, expected_exit, compile_errors = parse_expectations(source)

    exe_suffix = ".exe" if sys.platform == "win32" else ""
    exe_path = workdir / (test_path.stem + exe_suffix)

    compile_result = subprocess.run(
        [args.anvilc, str(test_path), "-o", str(exe_path), *args.flags],
        capture_output=True,
        text=True,
    )

    if compile_errors:
        if compile_result.returncode == 0:
            return fail("expected compilation to fail, but it succeeded")
        diagnostics = normalize(compile_result.stdout + compile_result.stderr)
        for expected in compile_errors:
            if expected not in diagnostics:
                return fail(
                    f"missing expected diagnostic {expected!r}\n--- got ---\n{diagnostics}"
                )
        return 0

    if compile_result.returncode != 0:
        return fail(
            "compilation failed\n"
            f"--- stdout ---\n{compile_result.stdout}\n"
            f"--- stderr ---\n{compile_result.stderr}"
        )

    run_result = subprocess.run(
        [str(exe_path)], capture_output=True, text=True, cwd=str(workdir)
    )

    actual_stdout = normalize(run_result.stdout)
    want_stdout = "".join(line + "\n" for line in expected_stdout)
    if actual_stdout != want_stdout:
        return fail(
            f"stdout mismatch\n--- expected ---\n{want_stdout}--- actual ---\n{actual_stdout}"
        )

    if run_result.returncode != expected_exit:
        return fail(f"exit code: expected {expected_exit}, got {run_result.returncode}")

    return 0


if __name__ == "__main__":
    sys.exit(main())
