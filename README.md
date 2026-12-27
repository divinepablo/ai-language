# Anvil

Anvil is a statically-typed, compiled systems programming language with capability
close to C — manual memory management, pointers, structs, direct C ABI interop, no
garbage collector, no exceptions — and a syntax that is deliberately its own.

**Status: 0.1.0 is the first release.** The language described here works and is tested on
Linux, macOS and Windows, but it is young: [before 1.0](docs/VERSIONING.md) a new version
may change it.

There are two compilers, and they give the same results:

- **`anvilc`** is written in C++20, as a pipeline of independent stages (lexer → parser →
  sema → MIR → backend). It generates native code and WebAssembly through LLVM.
- **`anvilc1`** is written in Anvil. It does everything up to code generation itself, and
  runs `anvilc` for that last step. Compiled by itself, it gives the same compiler again,
  byte for byte.

[ARCHITECTURE.md](ARCHITECTURE.md) has the state of each stage and
[docs/PROJECT_BRIEF.md](docs/PROJECT_BRIEF.md) the charter and phase plan.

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
| [docs/FIRST_PROJECT.md](docs/FIRST_PROJECT.md)      | Building a small program with several files and tests, from nothing |
| [docs/COMING_FROM_C.md](docs/COMING_FROM_C.md)      | C on the left, Anvil on the right                              |
| [docs/CLI.md](docs/CLI.md)                          | Every command and option of `anvil` and `anvilc`               |
| [docs/PROJECTS.md](docs/PROJECTS.md), [TESTING.md](docs/TESTING.md), [DEBUGGING.md](docs/DEBUGGING.md), [EDITORS.md](docs/EDITORS.md), [CROSS_COMPILING.md](docs/CROSS_COMPILING.md), [C_INTEROP.md](docs/C_INTEROP.md) | Guides to one task each |
| [playground/](playground/README.md)                | Try Anvil in the browser: [open it](https://divinepablo.github.io/ai-language/playground/) |
| [docs/PACKAGES.md](docs/PACKAGES.md)                | Using and publishing packages                                  |
| [CHANGELOG.md](CHANGELOG.md), [docs/VERSIONING.md](docs/VERSIONING.md) | What changed, and what version numbers promise |
| [LANGUAGE_REFERENCE.md](LANGUAGE_REFERENCE.md)      | The precise grammar (EBNF), precedence table, and typing rules |
| [DIAGNOSTICS.md](DIAGNOSTICS.md)                    | Every error code, and the rules for writing error messages     |
| [ARCHITECTURE.md](ARCHITECTURE.md)                  | How the compiler is built, and its current state               |
| [DECISIONS.md](DECISIONS.md)                         | Design decisions and the reasoning behind them                 |
| [docs/PROJECT_BRIEF.md](docs/PROJECT_BRIEF.md)      | The project charter and phase plan                             |
| [CONTRIBUTING.md](CONTRIBUTING.md)                  | Reporting problems, proposing changes, working on the code and the docs |
| [www/](www/README.md)                               | The website, which is made from these documents                |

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

The language is specified in [LANGUAGE_REFERENCE.md](LANGUAGE_REFERENCE.md); design
decisions and their rationale are logged in [DECISIONS.md](DECISIONS.md).

## Installing

Download Anvil for your system, unpack it and put it on your `PATH`. There is nothing to
build.

| System                             | Download                                                     |
| ---------------------------------- | ------------------------------------------------------------ |
| Linux, x86-64 (glibc 2.35 or newer) | [anvil-linux-x64.tar.gz][linux-x64]     |
| Linux, ARM64 (glibc 2.35 or newer)  | [anvil-linux-arm64.tar.gz][linux-arm64] |
| macOS 26 or newer, Apple silicon   | [anvil-macos-arm64.tar.gz][macos-arm64] |
| Windows, x86-64                    | [anvil-windows-x64.zip][windows-x64]    |

[linux-x64]: https://github.com/divinepablo/ai-language/releases/latest/download/anvil-linux-x64.tar.gz
[linux-arm64]: https://github.com/divinepablo/ai-language/releases/latest/download/anvil-linux-arm64.tar.gz
[macos-arm64]: https://github.com/divinepablo/ai-language/releases/latest/download/anvil-macos-arm64.tar.gz
[windows-x64]: https://github.com/divinepablo/ai-language/releases/latest/download/anvil-windows-x64.zip

On Linux and macOS, for example, with the name of your download:

```console
$ curl -LO https://github.com/divinepablo/ai-language/releases/latest/download/anvil-linux-x64.tar.gz
$ tar -xzf anvil-linux-x64.tar.gz -C ~
$ export PATH="$HOME/anvil:$PATH"    # put this in your shell's startup file
$ anvil version
```

On macOS, use `curl` as above rather than a browser: macOS blocks unsigned programs that a
browser downloaded.

In PowerShell on Windows:

```powershell
curl.exe -LO https://github.com/divinepablo/ai-language/releases/latest/download/anvil-windows-x64.zip
tar -xf anvil-windows-x64.zip -C $HOME
```

Then add `anvil` in your home directory to `Path` under *Edit environment variables for your
account*.

Anvil leaves linking to a C toolchain, so you need one of those too:

- **Linux:** gcc or clang, for example `apt install gcc`.
- **macOS:** the command line tools, `xcode-select --install`.
- **Windows:** the Visual Studio Build Tools with the C++ workload, and
  [clang](https://github.com/llvm/llvm-project/releases), for example
  `winget install LLVM.LLVM`, on your `Path`.

Compiling to WebAssembly also takes `wasm-ld`, which comes with LLVM.

## Building

This is for working on Anvil itself, or for a system without a download. You need CMake 3.21 or newer, Ninja, Python 3.12 or newer, a C++20 compiler and LLVM
**22.1.5**. This script downloads the parts of LLVM that Anvil uses, about 2 GB to fetch
and 800 MB on disk:

```console
$ python3 tools/fetch_llvm.py llvm
```

LLVM publishes that release for x86-64 Linux and Windows and for ARM64 Linux and macOS.
On an Intel Mac you would have to build LLVM yourself, and Anvil has not been tried there.

The tests also use Node, `wasm-ld` (in `llvm/bin`) and gdb or lldb. The ones that need a
program you do not have are left out.

### Linux and macOS

LLVM needs the zstd library as well: `apt install libzstd-dev libxml2-dev zlib1g-dev` on Ubuntu, or
`brew install zstd` on macOS.

```console
$ export PATH="$PWD/llvm/bin:$PATH"
$ cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DLLVM_DIR="$PWD/llvm/lib/cmake/llvm"
$ cmake --build build
$ ctest --test-dir build -j 4
```

The programs are in `build/compiler/`: `anvil`, `anvilc`, `anvilc1`, `anvil-lsp` and
`anvil-repl`.

### Windows

You also need Visual Studio 2026 with the C++ workload. `clang-cl` comes with the LLVM
download; put `llvm\bin` on `PATH`.

Create a `CMakeUserPresets.json` (git-ignored) pointing at your LLVM:

```json
{
  "version": 3,
  "configurePresets": [
    {
      "name": "local",
      "inherits": "dev-msvc",
      "cacheVariables": {
        "LLVM_DIR": "${sourceDir}/llvm/lib/cmake/llvm"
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
completion and formatting. It asks the compiler, so the two never disagree.

For VS Code, [`tools/vscode-anvil/`](tools/vscode-anvil/README.md) adds highlighting
and snippets and starts the server without any settings:

```console
$ cd tools/vscode-anvil && npm install && npx @vscode/vsce package
$ code --install-extension anvil-0.2.0.vsix
```

## Repository layout

| Path                  | Contents                                                    |
| --------------------- | ----------------------------------------------------------- |
| `compiler/`           | `anvilc`: the code generator, and the C++ front end, which is frozen |
| `stdlib/`             | Anvil standard library, written in Anvil                    |
| `self-host/`          | `anvilc1`, the compiler written in Anvil, where the language is developed |
| `tests/unit/`         | C++ unit tests (Catch2, vendored in `tests/vendor/`)        |
| `tests/stage1/`       | Unit tests of `anvilc1`, in Anvil, and its recorded output  |
| `tests/golden/`       | End-to-end `.anv` programs + expected output                |
| `tests/bootstrap/`    | Checks that the self-hosted compiler matches `anvilc` and can build itself |
| `tools/`              | The `anvil` command, language server, VS Code extension, scripts |
| `docs/`               | Project charter and supporting documents                    |
| `www/`                | The documentation website                                   |

Naming note: "Anvil" / `.anv` / `anvilc` are the project's working names (kept from
the charter — see D-0001 in [DECISIONS.md](DECISIONS.md)).

## License

Anvil is under the [MIT license](LICENSE). The downloads also contain LLVM and a few other
libraries, whose licenses are in [THIRD_PARTY_LICENSES.txt](tools/release/THIRD_PARTY_LICENSES.txt).
