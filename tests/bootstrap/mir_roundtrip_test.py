#!/usr/bin/env python3
"""The MIR text form must be a faithful serialization, not just a dump.

Phase 7 needs a Stage 1 `anvilc` written in Anvil, and Stage 1 cannot contain a
backend -- LLVM headers are confined to the backend directory by invariant 1.
So the self-hosted front end reaches the backend by emitting MIR text that
`anvilc --from-mir` reads (D-0028). This test holds that seam to two properties:

  1. **Round-trip.** For every .anv file in the tree, printing, reading and
     reprinting the MIR must give byte-identical text. This catches anything
     the reader drops or reinterprets.

     So must the text with positions that `-g` writes (D-0044), and the LLVM IR made
     from it must be the IR that `-g` gives without the detour, debug info included.

  2. **Behaviour.** For every golden test that builds, the executable compiled
     *through MIR text* must produce the same stdout and exit code as the one
     compiled directly. This is the property that matters: round-tripping only
     proves the text survives, while this proves the module does.

Property 2 is what found `ret` and `ptradd` -- instructions whose printed form
omitted a type the backend reads, so a round-trip was perfect and the compiled
program crashed.

Usage: mir_roundtrip_test.py --anvilc <path> --root <repo> --workdir <dir>
                             --platform <dir>
"""

import argparse
import os
import pathlib
import subprocess
import sys

SEARCH_DIRS = ["stdlib", "self-host", "tests", "docs"]
EXE_SUFFIX = ".exe" if sys.platform == "win32" else ""


def run(command, **kwargs):
    return subprocess.run(command, capture_output=True, text=True, **kwargs)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvilc", required=True)
    parser.add_argument("--root", required=True)
    parser.add_argument("--workdir", required=True)
    parser.add_argument("--platform", required=True)
    args = parser.parse_args()

    anvilc = str(pathlib.Path(args.anvilc).resolve())
    root = pathlib.Path(args.root).resolve()
    workdir = pathlib.Path(args.workdir).resolve()
    workdir.mkdir(parents=True, exist_ok=True)

    # self-host/ does not compile without its platform layer.
    os.environ["ANVIL_PATH"] = str(pathlib.Path(args.platform).resolve())

    failures = []

    # --- 1. round-trip --------------------------------------------------
    sources = sorted(
        path
        for directory in SEARCH_DIRS
        for path in (root / directory).rglob("*.anv")
    )
    if not sources:
        print("FAIL: no .anv sources found", file=sys.stderr)
        return 1

    def debug_problem(source, name):
        """What the debug info loses on its way through MIR text, or None."""
        text, again, direct, via = (workdir / f"debug.{kind}"
                                    for kind in ("mir", "again.mir", "ll", "via.ll"))
        for command in ([str(source), "--emit=mir", "-g", "-o", str(text)],
                        [str(source), "--emit=llvm-ir", "-g", "-o", str(direct)],
                        ["--from-mir", str(text), "--emit=mir", "-g", "-o", str(again)],
                        ["--from-mir", str(text), "--emit=llvm-ir", "-g", "-o", str(via)]):
            done = run([anvilc, *command])
            if done.returncode != 0:
                return f"{name}: {command} failed\n{done.stdout}{done.stderr}"
        if text.read_bytes() != again.read_bytes():
            return f"{name}: reprinting changed the module with positions"
        want, got = (path.read_text(encoding="utf-8").splitlines() for path in (direct, via))
        if want != got:
            first = next((pair for pair in zip(want, got) if pair[0] != pair[1]), "the length")
            return f"{name}: -g gives other IR through MIR text: {first}"
        described.append("DILocalVariable" in direct.read_text(encoding="utf-8"))
        return None

    described = []
    printed = workdir / "printed.mir"
    reprinted = workdir / "reprinted.mir"
    roundtripped = 0
    for source in sources:
        emitted = run([anvilc, "--emit=mir", str(source), "-o", str(printed)])
        if emitted.returncode != 0:
            continue  # does not compile; nothing to serialize
        read_back = run([anvilc, "--from-mir", "--emit=mir", str(printed), "-o", str(reprinted)])
        name = source.relative_to(root)
        if read_back.returncode != 0:
            failures.append(f"{name}: the reader rejected its own output\n"
                            f"{read_back.stdout}{read_back.stderr}")
            continue
        roundtripped += 1
        problem = debug_problem(source, name)
        if problem:
            failures.append(problem)
        before = printed.read_text(encoding="utf-8")
        after = reprinted.read_text(encoding="utf-8")
        if before == after:
            continue
        before_lines = before.splitlines()
        after_lines = after.splitlines()
        detail = [f"{name}: reprinting changed the module:"]
        for index in range(max(len(before_lines), len(after_lines))):
            want = before_lines[index] if index < len(before_lines) else "<missing>"
            got = after_lines[index] if index < len(after_lines) else "<missing>"
            if want != got:
                detail.append(f"  line {index + 1}: printed  {want!r}")
                detail.append(f"            reread   {got!r}")
                if len(detail) > 7:
                    detail.append("  ...")
                    break
        failures.append("\n".join(detail))

    # --- 2. behaviour ---------------------------------------------------
    # Golden tests carry their own expectations and exercise the whole language;
    # compiling each one both ways and comparing is the real check.
    compared = 0
    for source in sorted((root / "tests" / "golden").glob("*.anv")):
        name = source.stem
        direct = workdir / (name + "-direct" + EXE_SUFFIX)
        built = run([anvilc, str(source), "-o", str(direct)])
        if built.returncode != 0:
            continue  # a negative test; it is not meant to build

        mir = workdir / (name + ".mir")
        run([anvilc, "--emit=mir", str(source), "-o", str(mir)])
        via = workdir / (name + "-viamir" + EXE_SUFFIX)
        rebuilt = run([anvilc, "--from-mir", str(mir), "-o", str(via)])
        if rebuilt.returncode != 0:
            failures.append(f"{source.relative_to(root)}: --from-mir failed to build\n"
                            f"{rebuilt.stdout}{rebuilt.stderr}")
            continue

        expected = run([str(direct)])
        actual = run([str(via)])
        compared += 1
        if (expected.returncode, expected.stdout) == (actual.returncode, actual.stdout):
            continue
        failures.append(
            f"{source.relative_to(root)}: compiling through MIR text changed behaviour\n"
            f"  direct:   exit {expected.returncode}, stdout {expected.stdout!r}\n"
            f"  via MIR:  exit {actual.returncode}, stdout {actual.stdout!r}"
        )

    # Failures first: the guard below exists to catch a vacuous pass, and
    # printing it ahead of the real diagnosis would bury it -- as it did the
    # first time this test caught a backend regression.
    if failures:
        print(f"FAIL: {len(failures)} problem(s):\n", file=sys.stderr)
        for failure in failures:
            print(failure, file=sys.stderr)
        return 1

    if not any(described):
        print("FAIL: none of the IR that was compared has debug info", file=sys.stderr)
        return 1

    if compared == 0:
        print("FAIL: no golden test was compared both ways", file=sys.stderr)
        return 1

    print(f"MIR text round-trips on {roundtripped} module(s), with debug info too; "
          f"{compared} golden test(s) behave identically when compiled through it")
    return 0


if __name__ == "__main__":
    sys.exit(main())
