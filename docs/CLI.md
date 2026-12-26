# Command reference

Two programs matter day to day: `anvil`, which looks after projects, and `anvilc`, the
compiler, which `anvil` runs for you. The test suite checks that every command and option
they have is on this page.

## `anvil`

Commands work anywhere inside a project. Those that take a `[file]` also work without one.

### `anvil new <name>`

Creates a project in a new directory `<name>`: a manifest, a program and a test.

### `anvil run [file] [--release] [-- args]`

Compiles and runs. Everything after `--` goes to the program. The exit code is the
program's own.

### `anvil test [file] [--filter <text>]`

Runs every function named `test_...`, each in its own process. With `--filter`, only those
whose name contains `<text>`. See [Testing](TESTING.md).

### `anvil check [file]`

Reports errors without building anything. This is the fastest way to find out whether a
program is valid.

### `anvil build [file] [--release]`

Writes an executable to `build/`.

`run`, `test` and `build` make debug builds, with checks and debug information.
`--release` turns on optimization and leaves both out. `test` has no such option.

### `anvil fmt [paths] [--check]`

Rewrites files in the standard layout: the given files and directories, or the whole
project. `--check` only lists the files that would change, and exits with 1 if there are any.

### `anvil watch [check|run|test]`

Repeats a command whenever a source file is saved, `check` unless you say otherwise. It
takes the same arguments as the command it repeats. Stop it with Ctrl+C.

### `anvil repl`

Tries out code a line at a time, and shows the value of each expression. Inside a project
you can import its modules.

### `anvil doc [--std] [-o dir]`

Writes a searchable reference page for the project and the standard library to
`build/doc/index.html`, or to `index.html` in the directory after `-o`. `--std` documents
the standard library alone.

### `anvil explain [code]`

Explains an error code such as E0300, or lists them all. The [error pages](../DIAGNOSTICS.md)
have the same text.

### `anvil version`, `anvil help`

Prints the versions of the compilers, and a summary of this page.

### Exit codes

| Code | Meaning |
| --- | --- |
| 0 | success |
| 1 | failure: an error in the program, a failed test, an unformatted file |
| 2 | wrong usage: an unknown command, option or file |

`anvil run` returns what the program returns.

## `anvilc`

```console
$ anvilc [options] <input.anv>
```

Compiles one program: the file you name and everything it imports. By default the result is
an executable for your machine. `anvilc1` takes the same options. It is the same compiler
written in Anvil, and uses `anvilc` to generate code.

### Options

| Option | |
| --- | --- |
| `-o <path>` | write the output there |
| `--emit=<kind>` | what to produce; see [below](#output-of---emit) |
| `--check` | report errors and stop |
| `-O0`, `-O1`, `-O2`, `-O3` | how much to optimize; `-O0` is the default |
| `-g` | include information for `gdb` and `lldb` |
| `--checks` | stop with a message on an index out of bounds, a null pointer or a division by zero |
| `--target=<triple>` | generate code for another system; see [Compiling for other systems](CROSS_COMPILING.md) |
| `--print-targets` | list the architectures |
| `-Xlink <arg>` | pass `<arg>` to the linker; repeat it for more |
| `--diagnostics=<fmt>` | `text`, or `json` for tools, which goes to standard output |
| `--from-mir` | the input is MIR text, as `--emit=mir` writes it |
| `--keep-temps` | keep the object file |
| `--version` | print the version |
| `-h`, `--help` | print a summary |

A debug build of `anvil` is `-g --checks`.

### Output of `--emit`

| Kind | |
| --- | --- |
| `exe` | an executable, the default |
| `obj` | an object file, not linked |
| `asm` | assembly |
| `llvm-ir` | LLVM's intermediate form, after optimization |
| `mir` | Anvil's own intermediate form, which `--from-mir` reads |
| `types` | the syntax tree with the type of every expression |
| `ast` | the syntax tree |
| `tokens` | the tokens |

Only `exe` needs a linker. The last four are for looking at. Their format can change in any
version.

### Exit codes

0 for success, 1 for errors in the program, 2 for wrong usage.

### `anvilc explain [code]`

The same as `anvil explain`.

## Environment variables

| Variable | Read by | |
| --- | --- | --- |
| `ANVIL_PATH` | both | more directories to look for modules in, separated by `;` on every system |
| `ANVIL_CC` | `anvilc` | the C compiler to link with, instead of `clang`, `gcc` or `cc` |
| `ANVIL_WASM_LD` | `anvilc` | the linker for WebAssembly, instead of `wasm-ld` |
| `ANVILC` | `anvil`, `anvil-lsp` | the compiler to run, instead of the `anvilc1` next to it |
| `ANVIL_BACKEND` | `anvilc1` | the `anvilc` that generates its code |
| `ANVIL_REPL` | `anvil` | the program behind `anvil repl` |
