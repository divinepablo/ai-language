# Changelog

What changed for people who use Anvil. [docs/VERSIONING.md](docs/VERSIONING.md) says what
version numbers promise. For the reasons behind changes, see [DECISIONS.md](DECISIONS.md).

## Unreleased

### Breaking

- Top-level names are private to their module. Write `pub` in front of a declaration that
  other modules use: `pub area :: fn(...)`. The compiler names each one that is missing it
  (E0205). Programs of a single file, `main` and `test_` functions need no change.
- `malloc`, `memcpy` and `memset` in `std.mem`, the counter `failures` in `std.testing`, and
  the parts of `std.panic` that the compiler calls are private. Use `alloc`, `copy`,
  `alloc_zeroed` and `failed`, or declare the C function yourself.

### Added

- Downloads for Linux on x86-64 and ARM64, macOS on ARM64 and Windows on x86-64. Installing
  Anvil no longer means building it.
- Anvil has a license, MIT.
- Linux on ARM64 is tested like the other systems.
- A website with all of the documentation, a page for every error code, and examples that run
  in the browser.
- A playground on the website, where the compiler itself runs in the browser.
- New documents: a first project from start to finish, a command reference, and guides to
  projects, testing, debugging, editors, other systems and calling C.

### Changed

- New language features will only be added to `anvilc1`, which `anvil` and the editor
  already use. `anvilc` keeps compiling the language as it is now.
- `anvil doc`, completion and suggestions leave out private names of other modules.

### Fixed

- Reaching through a module to one it imports, as in `a.io.print`, is now an error. The
  compiler used to accept it and then fail without a useful message.
- An unsigned index of a type narrower than a pointer, such as a `u8` of 128 or more, could
  access memory in front of the array, even with `--checks`.
- Shifting by an integer of another type, as in `x >> 7` with an `i64`, failed with E0603.

## 0.1.0 — 2026-12-26

The first numbered release.

### Added

- The language: structs, choices with `match`, arrays, slices, pointers with manual
  memory, function pointers, modules, and calls to C.
- `anvilc`, which compiles to native code and WebAssembly through LLVM.
- `anvilc1`, the same compiler written in Anvil, which can compile itself. It leaves code
  generation to `anvilc`.
- `anvil`, for everyday work: `new`, `run`, `test`, `check`, `build`, `fmt`, `watch`,
  `repl`, `doc` and `explain`.
- Projects with an `anvil.toml`, and packages from directories and Git repositories.
- Numbered errors with suggested fixes and longer explanations.
- `anvil-lsp`, a language server, and an extension for Visual Studio Code.
- Debug builds that stop with a location at an index out of bounds, a null pointer or a
  division by zero, and that work with gdb and lldb.
- Linux and Windows on x86-64, and macOS on ARM64.
- A playground, a tour of the language, and a guide for C programmers.

### Fixed

- `anvilc --emit=mir` rounded float constants to six digits, so a program built from that
  text with `--from-mir` computed with other numbers.
- Running out of stack in the REPL could crash the report of it as well.
- An integer literal used as a float, as in `x: f64 = 2`, became 0.0 or stopped the
  compiler.
- A global of function type did not compile.
- A name declared both as a function and as something else crashed the compiler.
