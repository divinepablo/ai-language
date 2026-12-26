#!/usr/bin/env python3
"""Stage 0 vs Stage 1: the self-hosted front end must agree with the C++ one.

Phase 7 ports the compiler into Anvil one stage at a time. This test compares
the two front ends. Over every .anv file in the tree it requires of the two binaries:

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

What invalid programs print is compared by diagnostics_test.py, and what `-g` and
`--checks` add by flags_test.py.

Stage 0 is frozen (D-0052). A file with a line `# after-freeze` uses something newer.
It is left out, with everything that uses it, here and in the other comparisons with Stage 0.

Usage: stage1_diff_test.py --anvilc <stage0> --stage1 <stage1> --root <repo>
                           --platform <dir>
"""

import argparse
import concurrent.futures
import os
import pathlib
import re
import subprocess
import sys

SEARCH_DIRS = ["stdlib", "self-host", "tests", "docs"]
AFTER_FREEZE = re.compile(rb"^# after-freeze\b", re.MULTILINE)
USE = re.compile(rb"^use\s+([\w.]+)", re.MULTILINE)


def shared_sources(root):
    """Every .anv file in the tree that Stage 0 is meant to understand.

    That leaves out the marked ones and whatever uses them, directly or not.
    """
    texts = {path: path.read_bytes() for directory in SEARCH_DIRS
             for path in (root / directory).rglob("*.anv")}
    newer = {path for path, text in texts.items() if AFTER_FREEZE.search(text)}
    fresh = newer
    while fresh:
        names = [path.relative_to(root).with_suffix("").as_posix() for path in fresh]
        fresh = {path for path, text in texts.items() if path not in newer
                 and any(f"/{name}".endswith("/" + used.decode().replace(".", "/"))
                         for used in USE.findall(text) for name in names)}
        newer = newer | fresh
    return sorted(texts.keys() - newer)


FLOAT = re.compile(r"\(float [^)]*\)")

# `fconst.f64 2` / `global @m.x: f64 = 2.5`: the operand is a float Stage 0
# printed with %g and Stage 1 printed verbatim from the source.
# With -g a position follows it.
FCONST = re.compile(r"^(\s*v\d+ = fconst\.f(?:32|64) )(\S+)( !\S+)?$")
FLOAT_GLOBAL = re.compile(r"^(global @\S+: f(?:32|64) = )(\S+)( !\S+)?$")


def float_operand(line: str):
    """Splits a line carrying a float operand into (the rest, value)."""
    for pattern in (FCONST, FLOAT_GLOBAL):
        found = pattern.match(line)
        if found:
            return (found.group(1), found.group(3)), found.group(2)
    return None


def mir_lines_agree(expected: str, actual: str) -> bool:
    """Compares MIR line by line, float operands numerically.

    Stage 0 prints the fewest digits that are exact ("2", "1e+06", D-0045) and
    Stage 1 the literal's source spelling ("2.0", "1000000.0"). Printf in Anvil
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
    parser.add_argument("--stage1", required=True)
    parser.add_argument("--root", required=True)
    parser.add_argument("--platform", required=True)
    args = parser.parse_args()

    anvilc = str(pathlib.Path(args.anvilc).resolve())
    root = pathlib.Path(args.root).resolve()
    stage1 = str(pathlib.Path(args.stage1).resolve())
    # self-host/ needs its platform layer; both sides get the same path.
    env = dict(os.environ, ANVIL_PATH=str(pathlib.Path(args.platform).resolve()))

    sources = shared_sources(root)
    if not sources:
        print("FAIL: no .anv sources found to compare", file=sys.stderr)
        return 1

    # Every dump of every file by both compilers, a few at a time: the processes
    # are independent and starting them is nearly all this test does.
    def dump(job):
        compiler, kind, source = job
        # A string read from the wrong buffer is arbitrary bytes; report it as a
        # mismatch rather than failing to decode it.
        return subprocess.run([compiler, f"--emit={kind}", str(source)], capture_output=True,
                              text=True, errors="replace", env=env)

    jobs = [(compiler, kind, source) for source in sources
            for kind in ("tokens", "ast", "types", "mir") for compiler in (anvilc, stage1)]
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        dumps = dict(zip(jobs, pool.map(dump, jobs)))

    # --- tokens ---------------------------------------------------------
    mismatches = []
    for source in sources:
        stage0 = dumps[anvilc, "tokens", source]
        ours = dumps[stage1, "tokens", source]

        if not stage0.stdout:
            mismatches.append(f"{source.relative_to(root)}: Stage 0 emitted no tokens")
            continue

        if normalize(stage0.stdout) != normalize(ours.stdout):
            expected = normalize(stage0.stdout).splitlines()
            actual = normalize(ours.stdout).splitlines()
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
        stage0 = dumps[anvilc, "ast", source]
        if stage0.returncode != 0 or not stage0.stdout:
            continue  # does not parse; Stage 0 prints no AST, nothing to compare
        ours = dumps[stage1, "ast", source]

        expected = normalize(stage0.stdout)
        actual = normalize(ours.stdout)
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
        stage0 = dumps[anvilc, "types", source]
        ours = dumps[stage1, "types", source]

        # Agreeing on accept-or-reject is what keeps a too-permissive Stage 1
        # honest; the dumps below can only speak for programs both accept.
        verdicts_compared += 1
        if (stage0.returncode == 0) != (ours.returncode == 0):
            accepted, rejected = ("Stage 0", "Stage 1") if stage0.returncode == 0 \
                else ("Stage 1", "Stage 0")
            mismatches.append(
                f"{source.relative_to(root)} (verdict): {accepted} accepts it, "
                f"{rejected} rejects it"
            )

        if stage0.returncode != 0 or not stage0.stdout:
            continue  # does not parse or does not type-check

        expected = normalize(stage0.stdout)
        actual = normalize(ours.stdout)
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
        stage0 = dumps[anvilc, "mir", source]
        if stage0.returncode != 0 or not stage0.stdout:
            continue  # does not parse or does not type-check
        ours = dumps[stage1, "mir", source]

        expected = stage0.stdout.replace("\r\n", "\n")
        actual = ours.stdout.replace("\r\n", "\n")
        mir_compared += 1

        if ours.returncode != 0:
            mismatches.append(
                f"{source.relative_to(root)} (MIR): Stage 1 exited with "
                f"{ours.returncode}"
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
