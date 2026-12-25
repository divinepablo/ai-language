#!/usr/bin/env python3
"""Stage 0 vs Stage 1: the self-hosted lexer must agree with the C++ one.

Phase 7 ports the compiler into Anvil one stage at a time. This test covers the
first stage: it builds `self-host/main.anv` (the Anvil lexer plus a token
dumper) with Stage 0, then runs both lexers over every .anv file in the tree
and requires their token streams to be byte-identical (D-0022).

`anvilc --emit=tokens` is the contract both sides print:

    <Kind> <begin>-<end>[ <payload>]

Byte offsets rather than line/column, because offsets remove a whole class of
divergence; payloads are the decimal value for integer and character literals
and the escaped text for string literals. Float values are deliberately absent
— matching printf output in two languages would test formatting, not lexing.

The corpus under tests/bootstrap/corpus/ holds inputs the real sources do not
reach. Some of it does not parse (`1..5`, `5.`) — that is intentional, and is
why token emission happens before the parser runs.

Usage: lexer_diff_test.py --anvilc <path> --root <repo> --workdir <dir>
"""

import argparse
import pathlib
import subprocess
import sys

SEARCH_DIRS = ["stdlib", "self-host", "tests", "docs"]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvilc", required=True)
    parser.add_argument("--root", required=True)
    parser.add_argument("--workdir", required=True)
    args = parser.parse_args()

    anvilc = str(pathlib.Path(args.anvilc).resolve())
    root = pathlib.Path(args.root).resolve()
    workdir = pathlib.Path(args.workdir).resolve()
    workdir.mkdir(parents=True, exist_ok=True)

    # --- build the Stage 1 lexer with Stage 0 ---------------------------
    suffix = ".exe" if sys.platform == "win32" else ""
    dumper = workdir / ("anvil-tokens" + suffix)
    built = subprocess.run(
        [anvilc, str(root / "self-host" / "main.anv"), "-o", str(dumper)],
        capture_output=True,
        text=True,
    )
    if built.returncode != 0:
        print(
            "FAIL: Stage 0 could not build the self-hosted lexer\n"
            f"{built.stdout}{built.stderr}",
            file=sys.stderr,
        )
        return 1

    sources = sorted(
        path
        for directory in SEARCH_DIRS
        for path in (root / directory).rglob("*.anv")
    )
    if not sources:
        print("FAIL: no .anv sources found to compare", file=sys.stderr)
        return 1

    mismatches = []
    for source in sources:
        stage0 = subprocess.run(
            [anvilc, "--emit=tokens", str(source)], capture_output=True, text=True
        )
        stage1 = subprocess.run([str(dumper), str(source)], capture_output=True, text=True)

        if not stage0.stdout:
            mismatches.append(f"{source.relative_to(root)}: Stage 0 emitted no tokens")
            continue

        if stage0.stdout.replace("\r\n", "\n") != stage1.stdout.replace("\r\n", "\n"):
            expected = stage0.stdout.replace("\r\n", "\n").splitlines()
            actual = stage1.stdout.replace("\r\n", "\n").splitlines()
            detail = [f"{source.relative_to(root)}:"]
            for index in range(max(len(expected), len(actual))):
                want = expected[index] if index < len(expected) else "<missing>"
                got = actual[index] if index < len(actual) else "<missing>"
                if want != got:
                    detail.append(f"  token {index}: stage0 {want!r} vs stage1 {got!r}")
                    if len(detail) > 6:
                        detail.append("  ...")
                        break
            mismatches.append("\n".join(detail))

    if mismatches:
        print(
            f"FAIL: {len(mismatches)} of {len(sources)} file(s) lex differently:\n",
            file=sys.stderr,
        )
        for mismatch in mismatches:
            print(mismatch, file=sys.stderr)
        return 1

    print(f"stage0/stage1 lexers agree on all {len(sources)} source file(s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
