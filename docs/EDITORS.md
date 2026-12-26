# Editor setup

`anvil-lsp` is a language server: a program that answers an editor's questions about Anvil
code. It is built with the compiler and works in any editor that speaks the Language Server
Protocol. You get errors as you type, go to definition, types and documentation on hover,
completion, an outline, and formatting.

## Visual Studio Code

The extension is not in the marketplace yet. Build it from the repository, which takes Node:

```console
$ cd tools/vscode-anvil
$ npm install
$ npx @vscode/vsce package
$ code --install-extension anvil-0.2.0.vsix
```

It finds `anvil-lsp` on your `PATH`. If yours is somewhere else, set `anvil.serverPath`.
Besides the server it adds highlighting and snippets. More in
[its README](../tools/vscode-anvil/README.md).

## Neovim

Version 0.11 and later need no plugin. In `init.lua`:

```lua
vim.filetype.add({ extension = { anv = 'anvil' } })
vim.lsp.config('anvil', {
  cmd = { 'anvil-lsp' },
  filetypes = { 'anvil' },
  root_markers = { 'anvil.toml', '.git' },
})
vim.lsp.enable('anvil')
```

## Helix

In `~/.config/helix/languages.toml`:

```toml
[language-server.anvil-lsp]
command = "anvil-lsp"

[[language]]
name = "anvil"
scope = "source.anvil"
file-types = ["anv"]
roots = ["anvil.toml"]
comment-token = "#"
indent = { tab-width = 4, unit = "    " }
language-servers = ["anvil-lsp"]
```

## Other editors

Start `anvil-lsp` without arguments for files that end in `.anv`. It talks over standard input
and output. The directory with `anvil.toml` is the project's root.

For colours, editors that read TextMate grammars can use
[`anvil.tmLanguage.json`](../tools/vscode-anvil/syntaxes/anvil.tmLanguage.json). This site
uses the same file.

## When nothing happens

- `anvil-lsp` needs `anvilc1` next to it, or its path in `ANVILC`. In a build of the
  repository they are together.
- Run `anvil check` in a terminal. The editor shows exactly the same errors, so if those are
  missing too, the editor is not the problem.
- In Visual Studio Code, set `anvil.trace.server` to `verbose` to see what the two say to
  each other.
