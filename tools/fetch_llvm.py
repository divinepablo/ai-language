#!/usr/bin/env python3
"""Downloads the parts of the pinned LLVM release that building Anvil needs.

    python tools/fetch_llvm.py <directory>

Then configure with -DLLVM_DIR=<directory>/lib/cmake/llvm. The whole release is several
gigabytes unpacked; this keeps LLVM's own libraries and headers, and wasm-ld for the
WebAssembly tests. On Windows it also keeps clang-cl, which compiles Anvil there.

For x86-64 Linux and Windows and for ARM64 Linux and macOS, the systems LLVM publishes
this release for.
"""

import fnmatch
import hashlib
import pathlib
import platform
import re
import shutil
import sys
import tarfile
import urllib.request

VERSION = "22.1.5"
URL = f"https://github.com/llvm/llvm-project/releases/download/llvmorg-{VERSION}/"
ARCHIVES = {
    ("Linux", "x86_64"):
    (f"LLVM-{VERSION}-Linux-X64.tar.xz",
     "04dfa3ab6f1c332dd73a057daeb8f48cdaacdef24178f8eccddf2cbfa8944aa4"),
    ("Linux", "aarch64"):
    (f"LLVM-{VERSION}-Linux-ARM64.tar.xz",
     "05e303cf01a97ca2a11e42e75ade839e85af274f84573554c5e5c05f714be989"),
    ("Darwin", "arm64"):
    (f"LLVM-{VERSION}-macOS-ARM64.tar.xz",
     "c4e5aa26d5bb9938237fa1626fe3b0506887b50026bac785b85dd3314be8d5e6"),
    ("Windows", "AMD64"):
    (f"clang+llvm-{VERSION}-x86_64-pc-windows-msvc.tar.xz",
     "52c15696665ec3010e100261cb2919d40712dbf871c9a2886a2e60b665bcd2c6"),
}

KEEP = ["include/llvm/*", "include/llvm-c/*", "lib/cmake/llvm/*", "lib/libLLVM*.a",
        "lib/LLVM*.lib", "bin/lld", "bin/lld.exe", "bin/ld64.lld", "bin/wasm-ld",
        "bin/wasm-ld.exe"]
KEEP_ON_WINDOWS = ["bin/clang.exe", "bin/clang-cl.exe", "bin/lld-link.exe", "lib/clang/*"]


class Hashing:
    """A stream that hashes what is read from it."""

    def __init__(self, stream):
        self.stream = stream
        self.hash = hashlib.sha256()

    def read(self, size=-1):
        data = self.stream.read(size)
        self.hash.update(data)
        return data


def unpack(stream, target: pathlib.Path, keep: list[str]) -> None:
    with tarfile.open(fileobj=stream, mode="r|xz") as archive:
        for member in archive:
            member.name = member.name.partition("/")[2]  # drop the top directory
            if member.islnk():
                member.linkname = member.linkname.partition("/")[2]
            if not member.isdir() and any(fnmatch.fnmatchcase(member.name, k) for k in keep):
                archive.extract(member, target, filter="data")


def allow_missing_files(target: pathlib.Path) -> None:
    """LLVM's CMake files refuse to load unless every file of the release exists. Drops that
    check for the ones left out."""
    for exports in (target / "lib/cmake/llvm").glob("LLVMExports-*.cmake"):
        lines = exports.read_text(encoding="utf-8").splitlines(keepends=True)
        kept = []
        for line in lines:
            check = re.match(r'list\(APPEND _cmake_import_check_files_for_\S+ (.*)\)', line)
            files = re.findall(r'"\$\{_IMPORT_PREFIX\}/([^"]+)"', check[1]) if check else []
            if all((target / name).exists() for name in files):
                kept.append(line)
        exports.write_text("".join(kept), encoding="utf-8")


def main() -> int:
    if len(sys.argv) != 2 or sys.argv[1].startswith("-"):
        sys.exit(__doc__)
    target = pathlib.Path(sys.argv[1]).resolve()
    if target.exists():
        sys.exit(f"{target} already exists")
    system = (platform.system(), platform.machine())
    if system not in ARCHIVES:
        sys.exit(f"LLVM {VERSION} has no release for {' '.join(system)}; build it from source")
    name, expected = ARCHIVES[system]

    print(f"Fetching {URL}{name}", flush=True)
    unfinished = target.with_name(target.name + ".unfinished")
    shutil.rmtree(unfinished, ignore_errors=True)
    unfinished.mkdir(parents=True)
    with urllib.request.urlopen(URL + name) as response:
        stream = Hashing(response)
        unpack(stream, unfinished, KEEP + (KEEP_ON_WINDOWS if system[0] == "Windows" else []))
        while stream.read(1 << 20):  # what follows the end of the archive
            pass
    if stream.hash.hexdigest() != expected:
        shutil.rmtree(unfinished)
        sys.exit(f"{name} has the wrong checksum: {stream.hash.hexdigest()}")
    allow_missing_files(unfinished)
    unfinished.rename(target)
    print(f"LLVM {VERSION} is in {target}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
