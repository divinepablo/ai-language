#!/usr/bin/env python3
"""Enforces ARCHITECTURE.md invariant 1: the portability boundary.

No LLVM (or clang) header may be included anywhere except under
compiler/*/backend/llvm/. CMake already keeps LLVM's include directories
PRIVATE to anvil_backend_llvm, but that only breaks the build if someone also
adds the include path; this check makes the rule explicit and cheap to verify.

Usage: check_layering.py <repo-root>
"""

import pathlib
import re
import sys

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"](llvm|llvm-c|clang)/', re.MULTILINE)
ALLOWED_DIR_PARTS = ("backend", "llvm")
SOURCE_SUFFIXES = {".cpp", ".hpp", ".h", ".cc", ".c"}


def is_allowed(path: pathlib.Path) -> bool:
    parts = path.parts
    for i in range(len(parts) - 1):
        if parts[i] == ALLOWED_DIR_PARTS[0] and parts[i + 1] == ALLOWED_DIR_PARTS[1]:
            return True
    return False


def main() -> int:
    root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".").resolve()
    compiler_dir = root / "compiler"
    if not compiler_dir.is_dir():
        print(f"error: no compiler/ directory under {root}", file=sys.stderr)
        return 2

    violations = []
    for path in sorted(compiler_dir.rglob("*")):
        if path.suffix not in SOURCE_SUFFIXES or not path.is_file():
            continue
        if is_allowed(path.relative_to(root)):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for match in INCLUDE_RE.finditer(text):
            line = text.count("\n", 0, match.start()) + 1
            violations.append(f"{path.relative_to(root)}:{line}: includes an LLVM header")

    if violations:
        print("portability boundary violated (ARCHITECTURE.md invariant 1):", file=sys.stderr)
        for violation in violations:
            print(f"  {violation}", file=sys.stderr)
        print(
            "\nLLVM headers are allowed only under compiler/*/backend/llvm/.",
            file=sys.stderr,
        )
        return 1

    print("portability boundary OK: no LLVM headers outside backend/llvm/")
    return 0


if __name__ == "__main__":
    sys.exit(main())
