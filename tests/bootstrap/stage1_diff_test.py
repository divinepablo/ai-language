#!/usr/bin/env python3
"""Stage 0 vs Stage 1: the self-hosted front end must agree with the C++ one.

Phase 7 ports the compiler into Anvil one stage at a time. This test covers the
stages ported so far. It builds `self-host/main.anv` with Stage 0, then over
every .anv file in the tree requires:

  * identical token streams (`--emit=tokens`, D-0022),
  * identical ASTs (`--emit=ast`, D-0023),
  * identical typed ASTs (`--emit=types`, D-0024),
  * the same verdict on whether the program is valid at all, and
  * identical MIR (`--emit=mir`, D-0025).

The verdict is checked separately from the dumps because the dumps can only
compare programs both stages accept: a Stage 1 that accepts *more* than Stage 0
prints exactly the same thing for every valid program.

`anvilc --emit=tokens` is the contract both sides print:

    <Kind> <begin>-<end>[ <payload>]

Byte offsets rather than line/column, because offsets remove a whole class of
divergence; payloads are the decimal value for integer and character literals
and the escaped text for string literals. Float values are deliberately absent
— matching printf output in two languages would test formatting, not lexing.

The corpus under tests/bootstrap/corpus/ holds inputs the real sources do not
reach. Some of it does not parse (`1..5`, `5.`) — that is intentional, and is
why token emission happens before the parser runs.

Usage: stage1_diff_test.py --anvilc <path> --root <repo> --workdir <dir>
"""

import argparse
import os
import pathlib
import re
import subprocess
import sys

SEARCH_DIRS = ["stdlib", "self-host", "tests", "docs"]


FLOAT = re.compile(r"\(float [^)]*\)")

# `fconst.f64 2` / `global @m.x: f64 = 2.5`: the operand is a float Stage 0
# printed with %g and Stage 1 printed verbatim from the source.
FCONST = re.compile(r"^(\s*v\d+ = fconst\.f(?:32|64) )(\S+)$")
FLOAT_GLOBAL = re.compile(r"^(global @\S+: f(?:32|64) = )(\S+)$")


def float_operand(line: str):
    """Splits a line carrying a float operand into (prefix, value)."""
    for pattern in (FCONST, FLOAT_GLOBAL):
        found = pattern.match(line)
        if found:
            return found.group(1), found.group(2)
    return None


def mir_lines_agree(expected: str, actual: str) -> bool:
    """Compares MIR line by line, float operands numerically.

    Stage 0 prints a float with %g ("2", "1e+06") and Stage 1 prints the
    literal's source spelling ("2.0", "1000000.0"). Reimplementing %g in Anvil
    would test formatting rather than lowering, so these are parsed and
    compared as numbers -- which keeps the value itself under test, unlike
    eliding it (D-0025).
    """
    want_lines = expected.splitlines()
    got_lines = actual.splitlines()
    if len(want_lines) != len(got_lines):
        return False
    return all(mir_line_agrees(w, g) for w, g in zip(want_lines, got_lines))


def mir_line_agrees(want: str, got: str) -> bool:
    if want == got:
        return True
    want_parts = float_operand(want)
    got_parts = float_operand(got)
    if not want_parts or not got_parts:
        return False
    if want_parts[0] != got_parts[0]:
        return False
    try:
        return float(want_parts[1]) == float(got_parts[1])
    except ValueError:
        return False


def normalize(text: str) -> str:
    """CRLF-insensitive, and with float literal values elided."""
    return FLOAT.sub("(float ?)", text.replace("\r\n", "\n"))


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

    # Stage 0 finds the stdlib relative to its own executable; the Stage 1
    # dumper is built into the work directory, so it is told where to look.
    # Both sides search ANVIL_PATH, so this changes nothing about the inputs.
    env = dict(os.environ, ANVIL_PATH=str(root / "stdlib"))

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

    # --- tokens ---------------------------------------------------------
    mismatches = []
    for source in sources:
        stage0 = subprocess.run(
            [anvilc, "--emit=tokens", str(source)], capture_output=True, text=True
        )
        stage1 = subprocess.run([str(dumper), str(source)], capture_output=True, text=True)

        if not stage0.stdout:
            mismatches.append(f"{source.relative_to(root)}: Stage 0 emitted no tokens")
            continue

        if normalize(stage0.stdout) != normalize(stage1.stdout):
            expected = normalize(stage0.stdout).splitlines()
            actual = normalize(stage1.stdout).splitlines()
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

    # --- ASTs -----------------------------------------------------------
    # One normalization, deliberate: float literals are printed by Stage 0 as
    # %g of the parsed double and by Stage 1 as the literal's source text.
    # Matching printf across two languages would test formatting rather than
    # parsing, so the value is elided on both sides; the literal's position and
    # kind are still compared (D-0023).
    #
    # Both sides print one `(file ...)` block per module in the import graph,
    # root first, so this also pins the Stage 1 loader's search order and walk
    # order to Stage 0's (D-0018).
    ast_compared = 0
    for source in sources:
        stage0 = subprocess.run(
            [anvilc, "--emit=ast", str(source)], capture_output=True, text=True
        )
        if stage0.returncode != 0 or not stage0.stdout:
            continue  # does not parse; Stage 0 prints no AST, nothing to compare
        stage1 = subprocess.run(
            [str(dumper), "--ast", str(source)], capture_output=True, text=True, env=env
        )

        expected = normalize(stage0.stdout)
        actual = normalize(stage1.stdout)
        ast_compared += 1

        if expected != actual:
            expected_lines = expected.splitlines()
            actual_lines = actual.splitlines()
            detail = [f"{source.relative_to(root)} (AST):"]
            for index in range(max(len(expected_lines), len(actual_lines))):
                want = expected_lines[index] if index < len(expected_lines) else "<missing>"
                got = actual_lines[index] if index < len(actual_lines) else "<missing>"
                if want != got:
                    detail.append(f"  line {index + 1}: stage0 {want!r}")
                    detail.append(f"            stage1 {got!r}")
                    if len(detail) > 7:
                        detail.append("  ...")
                        break
            mismatches.append("\n".join(detail))

    # --- types ----------------------------------------------------------
    # Whole-program, both sides: every module in the import graph is checked,
    # and the root module's typed AST is what gets dumped (D-0030).
    types_compared = 0
    verdicts_compared = 0
    for source in sources:
        stage0 = subprocess.run(
            [anvilc, "--emit=types", str(source)], capture_output=True, text=True
        )
        stage1 = subprocess.run(
            [str(dumper), "--types", str(source)], capture_output=True, text=True, env=env
        )

        # Agreeing on accept-or-reject is what keeps a too-permissive Stage 1
        # honest; the dumps below can only speak for programs both accept.
        verdicts_compared += 1
        if (stage0.returncode == 0) != (stage1.returncode == 0):
            accepted, rejected = ("Stage 0", "Stage 1") if stage0.returncode == 0 \
                else ("Stage 1", "Stage 0")
            mismatches.append(
                f"{source.relative_to(root)} (verdict): {accepted} accepts it, "
                f"{rejected} rejects it"
            )

        if stage0.returncode != 0 or not stage0.stdout:
            continue  # does not parse or does not type-check

        expected = normalize(stage0.stdout)
        actual = normalize(stage1.stdout)
        types_compared += 1

        if expected != actual:
            expected_lines = expected.splitlines()
            actual_lines = actual.splitlines()
            detail = [f"{source.relative_to(root)} (types):"]
            for index in range(max(len(expected_lines), len(actual_lines))):
                want = expected_lines[index] if index < len(expected_lines) else "<missing>"
                got = actual_lines[index] if index < len(actual_lines) else "<missing>"
                if want != got:
                    detail.append(f"  line {index + 1}: stage0 {want!r}")
                    detail.append(f"            stage1 {got!r}")
                    if len(detail) > 7:
                        detail.append("  ...")
                        break
            mismatches.append("\n".join(detail))

    # --- MIR ------------------------------------------------------------
    # Whole-program, both sides: one MIR module holding every module in the
    # import graph (D-0031), so this also pins module order, link names and
    # string interning across modules.
    mir_compared = 0
    for source in sources:
        stage0 = subprocess.run(
            [anvilc, "--emit=mir", str(source)], capture_output=True, text=True
        )
        if stage0.returncode != 0 or not stage0.stdout:
            continue  # does not parse or does not type-check
        stage1 = subprocess.run(
            [str(dumper), "--mir", str(source)],
            capture_output=True,
            text=True,
            # A string read from the wrong buffer is arbitrary bytes; report it
            # as a mismatch rather than failing to decode it.
            errors="replace",
            env=env,
        )

        expected = stage0.stdout.replace("\r\n", "\n")
        actual = stage1.stdout.replace("\r\n", "\n")
        mir_compared += 1

        if stage1.returncode != 0:
            mismatches.append(
                f"{source.relative_to(root)} (MIR): Stage 1 exited with "
                f"{stage1.returncode}"
            )

        if not mir_lines_agree(expected, actual):
            expected_lines = expected.splitlines()
            actual_lines = actual.splitlines()
            detail = [f"{source.relative_to(root)} (MIR):"]
            for index in range(max(len(expected_lines), len(actual_lines))):
                want = expected_lines[index] if index < len(expected_lines) else "<missing>"
                got = actual_lines[index] if index < len(actual_lines) else "<missing>"
                if not mir_line_agrees(want, got):
                    detail.append(f"  line {index + 1}: stage0 {want!r}")
                    detail.append(f"            stage1 {got!r}")
                    if len(detail) > 7:
                        detail.append("  ...")
                        break
            mismatches.append("\n".join(detail))

    if mismatches:
        print(f"FAIL: {len(mismatches)} mismatch(es):\n", file=sys.stderr)
        for mismatch in mismatches:
            print(mismatch, file=sys.stderr)
        return 1

    print(
        f"stage0/stage1 agree: tokens on all {len(sources)} file(s), "
        f"ASTs on {ast_compared} parseable file(s), "
        f"the accept/reject verdict on all {verdicts_compared} file(s), "
        f"typed ASTs on {types_compared} checkable file(s), "
        f"whole-program MIR on {mir_compared} file(s)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
