#!/usr/bin/env python3
"""Packs a Release build of Anvil for people who have none of what building it takes.

    python tools/release/package.py --source <checkout> --build <its build> --output <dir>

Writes anvil-<system>-<machine>.tar.gz, or .zip on Windows, and prints its path. Inside is
one directory, `anvil`, with the programs next to stdlib/, which is where they look for it.
Fails if a program needs a library that the system does not come with.
"""

import argparse
import pathlib
import platform
import re
import shutil
import subprocess
import sys
import tempfile

PROGRAMS = ["anvil", "anvilc", "anvilc1", "anvil-lsp", "anvil-repl"]
SYSTEMS = {"Linux": "linux", "Darwin": "macos", "Windows": "windows"}
MACHINES = {"x86_64": "x64", "AMD64": "x64", "aarch64": "arm64", "arm64": "arm64"}

# What a program may load at run time. Everything else has to be linked in.
LINUX_LIBRARIES = r"(libc|libm|libpthread|libdl|librt|ld-linux-[\w-]+)\.so\.\d+"
MACOS_LIBRARIES = r"(/usr/lib/|/System/Library/).*"

README = """\
Anvil {version}

Put this directory on your PATH, or link to its programs from one that is. They have to
stay together, next to stdlib/.

Building a program also takes a C toolchain, which links it: clang or gcc on Linux, the
command line tools on macOS (xcode-select --install), and on Windows both clang and the
Visual Studio Build Tools with the C++ workload.

    anvil new hello
    cd hello
    anvil run

Guide and reference: https://github.com/divinepablo/ai-language/tree/v{version}#documentation
"""


def foreign_libraries(program: pathlib.Path) -> list[str]:
    """The libraries that `program` loads and a fresh system may not have."""
    if platform.system() == "Linux":
        out = subprocess.run(["readelf", "-d", program], check=True, capture_output=True, text=True)
        needed, own = re.findall(r"\(NEEDED\).*\[(.*)\]", out.stdout), LINUX_LIBRARIES
    elif platform.system() == "Darwin":
        out = subprocess.run(["otool", "-L", program], check=True, capture_output=True, text=True)
        needed, own = re.findall(r"^\t(\S+)", out.stdout, re.MULTILINE), MACOS_LIBRARIES
    else:
        return []  # the build links the C runtime statically, and LLVM has no DLLs
    return [name for name in needed if not re.fullmatch(own, name)]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", required=True, type=pathlib.Path)
    parser.add_argument("--build", required=True, type=pathlib.Path)
    parser.add_argument("--output", required=True, type=pathlib.Path)
    args = parser.parse_args()

    system = platform.system()
    name = f"anvil-{SYSTEMS[system]}-{MACHINES[platform.machine()]}"
    version = re.search(r"project\(anvil\s+VERSION ([\d.]+)",
                        (args.source / "CMakeLists.txt").read_text(encoding="utf-8"))[1]
    args.output.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory() as scratch:
        root = pathlib.Path(scratch) / "anvil"
        root.mkdir()
        for program in PROGRAMS:
            file = program + (".exe" if system == "Windows" else "")
            shutil.copy2(args.build / "compiler" / file, root / file)
            if system == "Linux":
                subprocess.run(["strip", root / file], check=True)
            if foreign := foreign_libraries(root / file):
                sys.exit(f"{file} needs {', '.join(foreign)}, which users may not have")
        shutil.copytree(args.source / "stdlib", root / "stdlib")
        shutil.copy2(pathlib.Path(__file__).parents[2] / "LICENSE", root)
        shutil.copy2(pathlib.Path(__file__).with_name("THIRD_PARTY_LICENSES.txt"), root)
        (root / "README.txt").write_text(README.format(version=version), encoding="utf-8")
        print(shutil.make_archive(str(args.output / name),
                                  "zip" if system == "Windows" else "gztar", scratch, "anvil"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
