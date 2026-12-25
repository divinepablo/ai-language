#!/usr/bin/env python3
"""Tests anvilc --check --diagnostics=json, the interface the language server
(tools/vscode-anvil) depends on.

Usage: check_json_test.py --anvilc <path> --golden <dir> --workdir <dir>
"""

import argparse
import json
import pathlib
import subprocess
import sys


def run(anvilc: str, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run([anvilc, *args], capture_output=True, text=True)


def fail(message: str) -> int:
    print(f"FAIL: {message}", file=sys.stderr)
    return 1


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvilc", required=True)
    parser.add_argument("--golden", required=True)
    parser.add_argument("--workdir", required=True)
    args = parser.parse_args()

    golden = pathlib.Path(args.golden)
    workdir = pathlib.Path(args.workdir)
    workdir.mkdir(parents=True, exist_ok=True)

    # 1. A file with sema errors: exit 1, machine-readable positions.
    result = run(args.anvilc, "--check", "--diagnostics=json", str(golden / "bad_types.anv"))
    if result.returncode != 1:
        return fail(f"bad_types: expected exit 1, got {result.returncode}")
    payload = json.loads(result.stdout)
    if payload.get("version") != 1:
        return fail("bad_types: missing version field")
    diags = payload["diagnostics"]
    if len(diags) < 2:
        return fail(f"bad_types: expected >= 2 diagnostics, got {len(diags)}")
    first = diags[0]
    if first["severity"] != "error":
        return fail(f"bad_types: first severity {first['severity']!r}")
    if first.get("code") != "E0301":
        return fail(f"bad_types: first code {first.get('code')!r}")
    if "operator '+'" not in first["message"]:
        return fail(f"bad_types: unexpected first message {first['message']!r}")
    if (first["line"], first["col"]) != (11, 14):
        return fail(f"bad_types: expected 11:14, got {first['line']}:{first['col']}")
    if first["endCol"] <= first["col"] and first["endLine"] == first["line"]:
        return fail("bad_types: end does not extend past start")
    if not first["file"].endswith("bad_types.anv"):
        return fail(f"bad_types: unexpected file {first['file']!r}")

    # 2. A clean file: exit 0, empty diagnostics array.
    result = run(args.anvilc, "--check", "--diagnostics=json", str(golden / "hello_arith.anv"))
    if result.returncode != 0:
        return fail(f"hello_arith: expected exit 0, got {result.returncode}\n{result.stdout}")
    if json.loads(result.stdout)["diagnostics"] != []:
        return fail("hello_arith: expected no diagnostics")

    # 3. Phase-5 features (structs) must pass --check: the check stops after
    #    sema and never reports codegen's "not supported yet" diagnostics.
    structs = workdir / "structs_check.anv"
    structs.write_text(
        "module structs_check\n"
        "Point :: struct {\n"
        "    x: i32\n"
        "    y: i32\n"
        "}\n"
        "main :: fn() -> i32 {\n"
        "    p := Point{ x: 1, y: 2 }\n"
        "    return p.x + p.y\n"
        "}\n",
        encoding="utf-8",
    )
    result = run(args.anvilc, "--check", "--diagnostics=json", str(structs))
    if result.returncode != 0:
        return fail(f"structs: --check rejected Phase-5 features\n{result.stdout}")
    if json.loads(result.stdout)["diagnostics"] != []:
        return fail("structs: expected no diagnostics under --check")

    # 3b. Notes ride along with the diagnostic they explain, carrying their
    #     own position so editors can link to them.
    noted = workdir / "noted.anv"
    noted.write_text(
        "module noted\n"
        "main :: fn() {\n"
        "    count := 1\n"
        "    count := 2\n"
        "}\n",
        encoding="utf-8",
    )
    result = run(args.anvilc, "--check", "--diagnostics=json", str(noted))
    if result.returncode != 1:
        return fail(f"noted: expected exit 1, got {result.returncode}")
    diags = json.loads(result.stdout)["diagnostics"]
    if len(diags) != 1:
        return fail(f"noted: expected 1 diagnostic, got {len(diags)}")
    if "redeclaration" not in diags[0]["message"]:
        return fail(f"noted: unexpected message {diags[0]['message']!r}")
    notes = diags[0].get("notes")
    if not notes or len(notes) != 1:
        return fail(f"noted: expected 1 note, got {notes!r}")
    if "previous declaration" not in notes[0]["message"]:
        return fail(f"noted: unexpected note {notes[0]['message']!r}")
    if (notes[0].get("line"), notes[0].get("col")) != (3, 5):
        return fail(f"noted: note at {notes[0].get('line')}:{notes[0].get('col')}, want 3:5")

    # 3c. Suggested fixes are separate from the message.
    if diags[0].get("help") != ["to change the existing variable, use '=' instead of ':='"]:
        return fail(f"noted: unexpected help {diags[0].get('help')!r}")

    # 4. A span-less diagnostic (missing file) still forms valid JSON.
    result = run(args.anvilc, "--check", "--diagnostics=json", str(workdir / "no_such.anv"))
    if result.returncode == 0:
        return fail("missing file: expected failure")
    diags = json.loads(result.stdout)["diagnostics"]
    if len(diags) != 1 or "cannot open" not in diags[0]["message"]:
        return fail(f"missing file: unexpected diagnostics {diags!r}")
    if "line" in diags[0]:
        return fail("missing file: span-less diagnostic should omit positions")

    print("anvilc --check --diagnostics=json OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
