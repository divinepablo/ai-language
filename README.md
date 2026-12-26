# Anvil

Anvil is a statically-typed, compiled systems programming language with capability
close to C — manual memory management, pointers, structs, direct C ABI interop, no
garbage collector, no exceptions — and a syntax that is deliberately its own.

`anvilc`, the Stage 0 compiler, is written in C++20 and structured as a pipeline of
independent stages (lexer → parser → sema → MIR → backend), with LLVM as the primary
code-generation backend behind an abstract `CodegenBackend` interface. Self-hosting
(an Anvil compiler written in Anvil) is an explicit long-term goal.

**Status: Phase 6 complete — the v1 language is done and cross-compiles.** The whole
pipeline runs (lexer → parser → sema → MIR → LLVM → object → executable), the
language is feature-complete per the charter's self-hosting bar (structs, choices +
`match`, arrays, slices/`str`, pointers with manual allocation, function pointers,
multi-file modules, C FFI), and the same source compiles and runs on two
architectures — x86-64 and wasm32. The self-hosted front end (Phase 7) builds as
`anvilc1`, which uses `anvilc` only to generate code. See
[ARCHITECTURE.md](ARCHITECTURE.md) for per-stage state and
[docs/PROJECT_BRIEF.md](docs/PROJECT_BRIEF.md) for the charter and phase plan.

```console
$ anvilc tests/golden/hello_arith.anv -o hello && ./hello
hello from anvil
$ echo $?
76
```

Day to day you use `anvil`, which creates, runs, tests and formats projects:

```console
$ anvil new hello && cd hello
$ anvil run
Hello from Anvil!
$ anvil test && anvil fmt
```

## Documentation

| Document                                            | What it is                                                     |
| --------------------------------------------------- | -------------------------------------------------------------- |
| **[docs/GUIDE.md](docs/GUIDE.md)**                  | **Start here.** A practical, example-led guide to writing Anvil — every example is compiled by the test suite. |
| [docs/TOUR.md](docs/TOUR.md)                        | A tour of the language in eleven small programs                |
| [docs/COMING_FROM_C.md](docs/COMING_FROM_C.md)      | C on the left, Anvil on the right                              |
| [playground/](playground/README.md)                | Try Anvil in the browser; runs on your machine                 |
| [docs/PACKAGES.md](docs/PACKAGES.md)                | Using and publishing packages                                  |
| [CHANGELOG.md](CHANGELOG.md), [docs/VERSIONING.md](docs/VERSIONING.md) | What changed, and what version numbers promise |
| [LANGUAGE_REFERENCE.md](LANGUAGE_REFERENCE.md)      | The precise grammar (EBNF), precedence table, and typing rules |
| [DIAGNOSTICS.md](DIAGNOSTICS.md)                    | Every error code, and the rules for writing error messages     |
| [ARCHITECTURE.md](ARCHITECTURE.md)                  | How the compiler is built, and its current state               |
| [DECISIONS.md](DECISIONS.md)                         | Design decisions and the reasoning behind them                 |
| [docs/PROJECT_BRIEF.md](docs/PROJECT_BRIEF.md)      | The project charter and phase plan                             |

## A taste of Anvil

Declarations are name-first (`name : type`, `name := value`, `name :: constant`),
statements end at newlines, pointers are `^T` with postfix `p^` dereference, and
conversions are always explicit:

```anvil
module geometry

puts :: extern fn(s: ^u8) -> i32

Point :: struct {
    x: i32
    y: i32
}

distance_sq :: fn(a: Point, b: Point) -> i32 {
    dx := a.x - b.x
    dy := a.y - b.y
    return dx * dx + dy * dy
}

factorial :: fn(n: i64) -> i64 {
    if n <= 1 {
        return 1
    }
    return n * factorial(n - 1)
}

main :: fn() -> i32 {
    puts("hello from anvil")
    total := 0
    for i in 1..11 {
        total += i
    }
    return cast(i32, factorial(10) % 256)
}
```

(The `struct` above parses and type-checks today; lowering structs to code is Phase 5.)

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

Linking an executable shells out to a C toolchain driver (`clang`/`gcc`/`cc`, or
whatever `ANVIL_CC` points at) — see D-0015. The other `--emit` modes need no linker.

## Using `anvil`

```
anvil new <name>              create a project
anvil run [file] [-- args]    compile and run
anvil test [--filter <text>]  run every function named test_...
anvil check | build           report errors | write an executable to build/
anvil fmt [--check]           rewrite files in the standard layout
anvil watch [check|run|test]  repeat a command whenever a file is saved
anvil repl                    try code a line at a time
anvil doc [--std] [-o dir]    write a searchable reference page from doc comments
```

`anvil help` has the full list and [the guide](docs/GUIDE.md#2-working-with-the-compiler)
the details.

## Using the compiler

```
anvilc [options] <input.anv>
anvilc explain [<code>]                explain an error code, or list them all

  -o <path>            write output to <path>
  --emit=<kind>        ast | mir | llvm-ir | asm | obj | exe   (default: exe)
  --check              parse and type-check only; no code generation
  --from-mir           input is MIR text, not Anvil source (skips the front end)
  --diagnostics=<fmt>  text | json   (json is the interface editors use)
  --target=<triple>    target triple (default: host)
  --print-targets      list the target architectures this build supports
  -Xlink <arg>         pass <arg> straight to the linker (repeatable)
  -O0 -O1 -O2 -O3      optimization level (default: -O0)
  -g                   include debug info for gdb and lldb
  --checks             stop with a located message on an index out of bounds, a null
                       pointer or a division by zero (what debug builds use)
  --keep-temps         keep the intermediate object file
  --version            print version information
```

`--emit=ast` and `--emit=mir` print the compiler's own intermediate forms, which is
the fastest way to see what a program actually means.

`--from-mir` runs the reverse: it reads MIR text and compiles it, skipping the front
end entirely. That is how a front end which is not this one -- the self-hosted Anvil
compiler -- reaches the backend, since the backend may not be duplicated outside
`compiler/src/backend/`. Anything `--emit=mir` writes, `--from-mir` reads:

```
anvilc --emit=mir hello.anv -o hello.mir
anvilc --from-mir hello.mir -o hello
```

For debug info, give `-g` both times; the text then says where in the source everything
came from.

## Cross-compilation

`--target=` accepts any triple this build supports (`--print-targets` lists them).
Native targets link through a C toolchain driver; wasm targets link with `wasm-ld`
and are **freestanding** — no libc, no entry point, so `extern` declarations become
imports the embedder supplies and the embedder calls the exported `main`:

```console
$ anvilc --target=wasm32-unknown-unknown program.anv -o program.wasm
$ node tests/cross/wasm_host.mjs program.wasm
```

`tests/cross/portable.anv` is compiled for both the host and wasm32 by the
`cross.portable` test, which requires the two to produce identical output — the same
source, one binary with 64-bit pointers and one with 32-bit.

## Editor support

`anvil-lsp`, built with the compiler, is a language server for any editor that
supports the protocol: errors as you type, go to definition, types on hover,
completion and formatting. It is the compiler's own front end, so it never disagrees
with `anvilc`.

For VS Code, [`tools/vscode-anvil/`](tools/vscode-anvil/README.md) adds highlighting
and snippets and starts the server without any settings:

```console
$ cd tools/vscode-anvil && npm install && npx @vscode/vsce package
$ code --install-extension anvil-0.2.0.vsix
```

## Repository layout

| Path                  | Contents                                                    |
| --------------------- | ----------------------------------------------------------- |
| `compiler/`           | Stage 0 compiler, C++20 (`include/anvil/` + `src/`)         |
| `stdlib/`             | Anvil standard library, written in Anvil (later phases)     |
| `self-host/`          | Self-hosted compiler source (Phase 7+)                      |
| `tests/unit/`         | C++ unit tests (Catch2, vendored in `tests/vendor/`)        |
| `tests/golden/`       | End-to-end `.anv` programs + expected output (Phase 4+)     |
| `tests/bootstrap/`    | Checks that the self-hosted compiler matches `anvilc` and can build itself |
| `tools/`              | The `anvil` command, language server, VS Code extension, scripts |
| `docs/`               | Project charter and supporting documents                    |

Naming note: "Anvil" / `.anv` / `anvilc` are the project's working names (kept from
the charter — see D-0001 in [DECISIONS.md](DECISIONS.md)).
