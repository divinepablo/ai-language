# Anvil for Visual Studio Code

Language support for `.anv` files.

- **Errors as you type**, exactly the ones the compiler reports, each with its
  code, its suggested fix, and links to related places in the source.
- **Go to definition** for functions, variables, types, fields, cases and
  modules, across files and into the standard library.
- **Hover** for the type of any name or literal, the declaration it came from
  and the comment above that declaration.
- **Completion** for names in scope, members after a `.`, module contents and
  import paths. On a pointer, choosing a field also writes the `^`.
- **Format document**, the same as `anvil fmt`.
- **Highlighting**, **snippets** (`fn`, `struct`, `if`, `for`, `match`,
  `test`, ...), outline and highlighting of a name's other uses.

## Requirements

`anvil-lsp`, which is built together with the compiler. The extension looks in the
workspace's own `build/compiler/` directory and then on `PATH`, so in a checkout of
the Anvil repository, or with the tools on your `PATH`, there is nothing to set up.

| Setting              | Default | Meaning                                         |
| -------------------- | ------- | ----------------------------------------------- |
| `anvil.serverPath`   | empty   | The `anvil-lsp` to use instead of looking for one. |
| `anvil.trace.server` | `off`   | Log the messages exchanged with the server.     |

After rebuilding the server, run **Anvil: Restart Language Server**.

## Development

The extension only starts the server. All language features are in
`tools/anvil-lsp`, so they work in any editor that speaks the
Language Server Protocol.

```console
$ npm install
$ npm test                      # compiles, then tests the extension and the server
$ npx @vscode/vsce package      # writes anvil-0.2.0.vsix
$ code --install-extension anvil-0.2.0.vsix
```

F5 in VS Code starts a second window with the extension loaded.
