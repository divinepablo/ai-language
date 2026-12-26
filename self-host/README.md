# Self-hosted compiler

The Stage 1 `anvilc`, written in Anvil (D-0038) and compiled by an earlier version of
itself, the [snapshot](snapshot/README.md) (D-0052). This is where the language is
developed; the C++ front end in `compiler/` is frozen. The
build puts it at `build/compiler/anvilc1`. It takes the same options as `anvilc`,
which it runs with `--from-mir` to generate code; `ANVIL_BACKEND` names a
different one.

| Files | |
| ----- | --- |
| `main.anv` | the driver |
| `token`, `lexer`, `ast`, `parser`, `loader`, `types`, `sema`, `mir`, `lower` | the front end, one module per stage |
| `diag`, `messages`, `suggest` | diagnostics; every message text is in `messages.anv` |
| `query`, `format`, `json` | answers for `anvil`, the language server and the REPL, and the formatter (D-0046) |
| `sink` | collects printed output |
| `snapshot/` | the compiler that compiles this one, as MIR text |
| `platform/windows`, `platform/macos`, `platform/posix` | the OS layer; the build puts one on `ANVIL_PATH` |

Compiled by itself, it gives the same compiler again (D-0043):

```
python tests/bootstrap/bootstrap_test.py
```

To check a file here by hand, put a platform directory on the path:

```
ANVIL_PATH=self-host/platform/windows anvilc1 --check self-host/main.anv
```
