# Anvil for Visual Studio Code

Language support for the Anvil systems programming language (`.anv` files).
Anvil's compiler, language reference, and this extension live together in the
Anvil repository (see `README.md` at the repository root).

## Features

- **Syntax highlighting** — TextMate grammar covering the full lexical grammar of
  LANGUAGE_REFERENCE.md §2: `#` comments, all keywords and primitive types, the
  name-first declaration forms (`name :: fn`, `name :: struct`, …), string/char
  escapes, and every numeric literal form.
- **Diagnostics as you type** — the language server runs
  `anvilc --check --diagnostics=json` on the buffer (debounced), so what you see
  in the editor is exactly what the compiler's parser and type checker say, with
  precise ranges. `--check` stops before code generation, so anything the
  compiler can type-check is reported, and nothing else.
- **Related locations** — compiler notes become clickable secondary locations, so
  "redeclaration of 'x'" links straight to the previous declaration, and an
  argument type error links to the parameter that set the expectation.
- **Outline / breadcrumbs** — document symbols for modules, functions, structs
  (with fields), choices (with cases), constants, and globals.
- **Completion** — keywords, primitive types, snippets for common constructs
  (`fn`, `struct`, `choice`, `if`, `for`, `match`, …), and words from the
  current file.
- **Hover** — documentation for keywords and primitive types.

## Requirements

A built `anvilc`. The server looks for `anvilc` on `PATH` by default; point the
`anvil.compilerPath` setting at your binary otherwise, e.g.:

```json
{
  "anvil.compilerPath": "C:/Users/you/anvil/build/compiler/anvilc.exe"
}
```

## Settings

| Setting              | Default  | Meaning                                    |
| -------------------- | -------- | ------------------------------------------ |
| `anvil.compilerPath` | `anvilc` | Path to the compiler used for diagnostics. |
| `anvil.trace.server` | `off`    | LSP traffic tracing for debugging.         |

## Development

```console
$ npm install
$ npm run compile     # tsc -> out/
$ npm test            # protocol-level test against the real server + anvilc
```

Launch the extension from VS Code with F5 (Extension Development Host), or
package and install it:

```console
$ npx @vscode/vsce package
$ code --install-extension anvil-0.1.0.vsix
```

The server test (`test/lsp_test.mjs`) speaks LSP over stdio to the compiled
server and asserts diagnostics, symbols, completion, and hover behavior; it
expects the compiler at `../../build/compiler/anvilc[.exe]` or in `$ANVILC`.
