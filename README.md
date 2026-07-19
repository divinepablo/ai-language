# Anvil

Anvil is a statically-typed, compiled systems programming language with capability
close to C — manual memory management, pointers, structs, direct C ABI interop, no
garbage collector, no exceptions — and a syntax that is deliberately its own.

`anvilc`, the Stage 0 compiler, is written in C++20 and structured as a pipeline of
independent stages (lexer → parser → sema → MIR → backend), with LLVM as the primary
code-generation backend behind an abstract `CodegenBackend` interface. Self-hosting
(an Anvil compiler written in Anvil) is an explicit long-term goal.

**Status: Phase 0 — scaffolding.** See [ARCHITECTURE.md](ARCHITECTURE.md) for the
current state of every pipeline stage, and [docs/PROJECT_BRIEF.md](docs/PROJECT_BRIEF.md)
for the full project charter and phase plan.

## A taste of Anvil

```anvil
module geometry

use std.io

Point :: struct {
    x: i32
    y: i32
}

distance_sq :: fn(a: Point, b: Point) -> i32 {
    dx := a.x - b.x
    dy := a.y - b.y
    return dx * dx + dy * dy
}

main :: fn() -> i32 {
    origin := Point{ x: 0, y: 0 }
    p      := Point{ x: 3, y: 4 }
    io.print_i32(distance_sq(origin, p))
    return 0
}
```

The language is specified in [LANGUAGE_REFERENCE.md](LANGUAGE_REFERENCE.md); design
decisions and their rationale are logged in [DECISIONS.md](DECISIONS.md).

## Building (Windows host)

Prerequisites:

- Visual Studio 2026 (18.x) with the C++ workload (MSVC + Windows SDK)
- CMake ≥ 3.21 and Ninja on `PATH`
- LLVM **22.1.5** development distribution (headers + static libs), i.e. the official
  `clang+llvm-22.1.5-x86_64-pc-windows-msvc` release archive, extracted somewhere local
- The LLVM 22.1.5 toolchain binaries (`clang-cl`) on `PATH` (official installer is fine)

Create a `CMakeUserPresets.json` (git-ignored) pointing at your LLVM:

```json
{
  "version": 3,
  "configurePresets": [
    {
      "name": "local",
      "inherits": "dev-msvc",
      "cacheVariables": {
        "LLVM_DIR": "C:/path/to/clang+llvm-22.1.5-x86_64-pc-windows-msvc/lib/cmake/llvm"
      }
    }
  ],
  "buildPresets": [{ "name": "local", "configurePreset": "local" }],
  "testPresets": [{ "name": "local", "configurePreset": "local", "output": { "outputOnFailure": true } }]
}
```

Then build and test from any shell (the wrapper imports the VS x64 developer
environment before running the given command):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\build.ps1 cmake --preset local
powershell -NoProfile -ExecutionPolicy Bypass -File tools\build.ps1 cmake --build --preset local
powershell -NoProfile -ExecutionPolicy Bypass -File tools\build.ps1 ctest --preset local
```

## Repository layout

| Path                  | Contents                                                    |
| --------------------- | ----------------------------------------------------------- |
| `compiler/`           | Stage 0 compiler, C++20 (`include/anvil/` + `src/`)         |
| `stdlib/`             | Anvil standard library, written in Anvil (later phases)     |
| `self-host/`          | Self-hosted compiler source (Phase 7+)                      |
| `tests/unit/`         | C++ unit tests (Catch2, vendored in `tests/vendor/`)        |
| `tests/golden/`       | End-to-end `.anv` programs + expected output (Phase 4+)     |
| `tests/bootstrap/`    | Stage 0/1/2 bootstrap comparison scripts (Phase 8)          |
| `tools/`              | Developer scripts                                           |
| `docs/`               | Project charter and supporting documents                    |

Naming note: "Anvil" / `.anv` / `anvilc` are the project's working names (kept from
the charter — see D-0001 in [DECISIONS.md](DECISIONS.md)).
