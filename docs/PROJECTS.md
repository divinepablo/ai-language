# Projects

A single file needs no project. Once there are several, or tests, `anvil new` makes one.

## Layout

```text
budget/
├── anvil.toml          the manifest
├── src/
│   ├── main.anv        module main, where the program starts
│   ├── entry.anv       module entry
│   └── report/
│       └── table.anv   module report.table
├── tests/
│   └── entry_test.anv  module entry_test
└── build/              everything Anvil makes; do not commit it
```

A module's name is its path inside `src/`, with dots. `use report.table` finds
`src/report/table.anv` from any file in the project. Commands work in every directory inside
the project.

## The manifest

```toml
[package]
name = "budget"
version = "0.1.0"
entry = "src/main.anv"

[dependencies]
shapes = { path = "../shapes" }
units = { git = "https://example.com/ana/units.git", rev = "v1.0.0" }
```

| Key | |
| --- | --- |
| `name` | what the project and its executable are called |
| `version` | yours to use; Anvil does not read it |
| `entry` | the file with `main`; its directory is where modules are looked up. `src/main.anv` when left out |
| `[dependencies]` | other projects whose modules you can import ([Packages](PACKAGES.md)) |

## Formatting

`anvil fmt` rewrites every file in the standard layout: indentation, spacing, blank lines and
the alignment of comments at the ends of lines. It has no settings. Where a line breaks is
up to you.

`anvil fmt --check` changes nothing. It lists the files that need formatting and exits with 1
if there are any. Before writing, the formatter makes sure that nothing but the layout has
changed.

## Documentation

Comment lines directly above a declaration are its documentation. A comment below the
`module` line, with an empty line after it, describes the module. `anvil doc` collects them
for all names marked `pub` into `build/doc/index.html`, together with those of the standard
library and of your dependencies. [The guide](GUIDE.md#documenting-code) shows what you can write in them.
