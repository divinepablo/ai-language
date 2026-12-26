#!/usr/bin/env python3
"""Enforces two rules about what may include what.

ARCHITECTURE.md invariant 1, the portability boundary:
No LLVM (or clang) header may be included anywhere except under
compiler/*/backend/llvm/. CMake already keeps LLVM's include directories
PRIVATE to anvil_backend_llvm, but that only breaks the build if someone also
adds the include path; this check makes the rule explicit and cheap to verify.

D-0046, the tools ask anvilc1: nothing under tools/ may include the C++ front end.
What a tool wants to know about Anvil source, it asks with `anvilc1 query`.

Usage: check_layering.py <repo-root>
"""

import pathlib
import re
import sys

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"](llvm|llvm-c|clang)/', re.MULTILINE)
FRONT_END_RE = re.compile(r'^\s*#\s*include\s*[<"]anvil/(lexer|ast|parser|sema|loader|mir/lower)\b',
                          re.MULTILINE)
ALLOWED_DIR_PARTS = ("backend", "llvm")
SOURCE_SUFFIXES = {".cpp", ".hpp", ".h", ".cc", ".c"}


def is_allowed(path: pathlib.Path) -> bool:
    parts = path.parts
    for i in range(len(parts) - 1):
        if parts[i] == ALLOWED_DIR_PARTS[0] and parts[i + 1] == ALLOWED_DIR_PARTS[1]:
            return True
    return False


def includes(root: pathlib.Path, top: pathlib.Path, pattern: re.Pattern, allowed) -> list[str]:
    """Every line under `top` with a forbidden include."""
    found = []
    for path in sorted(top.rglob("*")):
        if path.suffix not in SOURCE_SUFFIXES or not path.is_file():
            continue
        if allowed(path.relative_to(root)):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for match in pattern.finditer(text):
            line = text.count("\n", 0, match.start()) + 1
            found.append(f"{path.relative_to(root)}:{line}: {match.group(0).strip()}")
    return found


def main() -> int:
    root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".").resolve()
    compiler_dir = root / "compiler"
    if not compiler_dir.is_dir():
        print(f"error: no compiler/ directory under {root}", file=sys.stderr)
        return 2

    llvm = includes(root, compiler_dir, INCLUDE_RE, is_allowed)
    front_end = includes(root, root / "tools", FRONT_END_RE, lambda path: False)
    if llvm:
        print("portability boundary violated (ARCHITECTURE.md invariant 1):", *llvm,
              "LLVM headers are allowed only under compiler/*/backend/llvm/.",
              sep="\n  ", file=sys.stderr)
    if front_end:
        print("a tool uses the C++ front end (D-0046):", *front_end,
              "Tools ask `anvilc1 query` instead; see tools/anvil/compiler.hpp.",
              sep="\n  ", file=sys.stderr)
    if llvm or front_end:
        return 1

    print("layering OK: no LLVM headers outside backend/llvm/, no C++ front end in tools/")
    return 0


if __name__ == "__main__":
    sys.exit(main())
