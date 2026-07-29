#!/usr/bin/env python3
"""Cross-compilation test: one Anvil source, two target triples, same behavior.

Compiles the given .anv for the host and for wasm32-unknown-unknown, runs both
(the wasm module under Node via wasm_host.mjs), and requires that each matches
the expectations embedded in the source AND that the two agree with each other.
That agreement is the actual Phase 6 Definition of Done.

Expectations use the same comment syntax as tests/golden (expect-stdout,
expect-exit).

Usage: run_cross.py --anvilc <path> --workdir <dir> --node <path> <test.anv>
"""

import argparse
import pathlib
import subprocess
import sys

WASM_TRIPLE = "wasm32-unknown-unknown"


def parse_expectations(source: str):
    stdout_lines: list[str] = []
    exit_code = 0
    for raw in source.splitlines():
        line = raw.strip()
        if not line.startswith("#"):
            continue
        key, sep, value = line[1:].strip().partition(":")
        if not sep:
            continue
        key = key.strip().lower()
        value = value.strip()
        if key == "expect-stdout":
            stdout_lines.append(value)
        elif key == "expect-exit":
            exit_code = int(value)
    return "".join(line + "\n" for line in stdout_lines), exit_code


def normalize(text: str) -> str:
    return text.replace("\r\n", "\n").replace("\r", "\n")


def fail(message: str) -> int:
    print(f"FAIL: {message}", file=sys.stderr)
    return 1


def compile_for(anvilc: str, source: pathlib.Path, output: pathlib.Path, triple: str | None):
    args = [anvilc, str(source), "-o", str(output)]
    if triple:
        args.append(f"--target={triple}")
    return subprocess.run(args, capture_output=True, text=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvilc", required=True)
    parser.add_argument("--workdir", required=True)
    parser.add_argument("--node", required=True)
    parser.add_argument("test")
    args = parser.parse_args()

    source = pathlib.Path(args.test).resolve()
    workdir = pathlib.Path(args.workdir).resolve()
    workdir.mkdir(parents=True, exist_ok=True)
    host_shim = pathlib.Path(__file__).resolve().parent / "wasm_host.mjs"

    want_stdout, want_exit = parse_expectations(source.read_text(encoding="utf-8"))

    # ---- host target -----------------------------------------------------
    exe_suffix = ".exe" if sys.platform == "win32" else ""
    host_exe = workdir / (source.stem + "_host" + exe_suffix)
    built = compile_for(args.anvilc, source, host_exe, None)
    if built.returncode != 0:
        return fail(f"host compile failed\n{built.stdout}\n{built.stderr}")

    host_run = subprocess.run([str(host_exe)], capture_output=True, text=True, cwd=str(workdir))
    host_stdout = normalize(host_run.stdout)

    if host_stdout != want_stdout:
        return fail(
            f"host stdout mismatch\n--- expected ---\n{want_stdout}--- actual ---\n{host_stdout}"
        )
    if host_run.returncode != want_exit:
        return fail(f"host exit: expected {want_exit}, got {host_run.returncode}")

    # ---- wasm32 target ---------------------------------------------------
    wasm_module = workdir / (source.stem + ".wasm")
    built = compile_for(args.anvilc, source, wasm_module, WASM_TRIPLE)
    if built.returncode != 0:
        return fail(f"wasm compile failed\n{built.stdout}\n{built.stderr}")
    if not wasm_module.exists():
        return fail(f"wasm compile produced no output at {wasm_module}")

    wasm_run = subprocess.run(
        [args.node, str(host_shim), str(wasm_module)],
        capture_output=True,
        text=True,
        cwd=str(workdir),
    )
    wasm_stdout = normalize(wasm_run.stdout)

    if wasm_run.returncode == 2 and not wasm_stdout:
        return fail(f"wasm host refused the module: {wasm_run.stderr.strip()}")
    if wasm_stdout != want_stdout:
        return fail(
            f"wasm stdout mismatch\n--- expected ---\n{want_stdout}--- actual ---\n{wasm_stdout}"
        )
    if wasm_run.returncode != want_exit:
        return fail(f"wasm exit: expected {want_exit}, got {wasm_run.returncode}")

    # ---- the point of the exercise --------------------------------------
    if host_stdout != wasm_stdout:
        return fail(
            "host and wasm disagree\n"
            f"--- host ---\n{host_stdout}--- wasm ---\n{wasm_stdout}"
        )
    if host_run.returncode != wasm_run.returncode:
        return fail(
            f"host and wasm exit codes differ: {host_run.returncode} vs {wasm_run.returncode}"
        )

    print(f"cross-compilation OK: host and {WASM_TRIPLE} agree "
          f"(exit {host_run.returncode}, {len(host_stdout)} bytes of stdout)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
