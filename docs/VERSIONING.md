# Versions and compatibility

Anvil has one version number, shown by `anvil version`, for the compiler, the tools and
the standard library. Changes are listed in [CHANGELOG.md](../CHANGELOG.md).

## Before 1.0

The language is still being worked out.

- **0.x to 0.(x+1)** may change what a program means or stop it from compiling. Every such
  change is listed under **Breaking** in the changelog, with what to write instead.
- **0.x.y to 0.x.(y+1)** only fixes and adds. A correct program keeps working.

## From 1.0

Minor versions stop breaking programs too. A feature that has to go is first reported as
deprecated for at least one minor version, and goes in the next major one.

## What this covers

- the language, as [LANGUAGE_REFERENCE.md](../LANGUAGE_REFERENCE.md) describes it
- public names in the standard library that are documented
- the commands and options of `anvil` and `anvilc`, and their exit codes
- `anvil.toml`
- the numbers of errors, such as `E0300`, and the JSON that `anvilc` prints, which has a
  version of its own

It does not cover the wording of messages, the output of `--emit=ast`, `--emit=mir` and
`--emit=llvm-ir`, names without documentation, how fast or large a compiled program is, or
programs with undefined behaviour. Compiling a program that was accepted by mistake may
become an error in any version. The changelog says so when it does.

## Making a release

1. Set the version in `CMakeLists.txt`, `compiler/src/driver/main.cpp` and
   `self-host/main.anv`.
2. In the changelog, rename **Unreleased** to the version and date, and start a new
   **Unreleased** section.
3. Run the full test suite, commit, and tag the commit `v` and the version.
4. Push the tag. The Release workflow builds the downloads, tries each on a fresh machine and
   attaches them to the release. It creates the release from the changelog if you have not
   made one.
