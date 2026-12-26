# Anvil playground

A page to write and run Anvil in, with the tour's examples and links that carry a whole
program. It is [on the website](https://divinepablo.github.io/ai-language/playground/), and
can run on your own machine:

```console
$ python3 playground/server.py
Anvil playground: http://127.0.0.1:8000/
```

It needs a built `anvilc1` (found in `build/compiler/`, on `PATH`, or given with
`--anvilc`) with `anvilc` next to it, `wasm-ld`, and Python 3.10 or later. There is nothing to install.

## Two ways to compile

| | on the website | `server.py` |
| --- | --- | --- |
| compiler | `anvilc1` as WebAssembly, in the browser | your `anvilc1`, on the server |
| code generator | `codegen.js` | LLVM |
| to host it | files | a process that reads strangers' programs |

`play.js` is the editor and `runtime.js` runs the result, for both. In the browser,
`compiler.js` gives `anvilc1` the program and the standard library as files and gets MIR
back. `mir.js` reads that, and `codegen.js` writes a WebAssembly module, much as
`compiler/src/backend/llvm/llvm_backend.cpp` does. A new MIR instruction needs a change in
both. `build.mjs` makes the two files that are not in the repository:

```console
$ node playground/build.mjs build/compiler/anvilc1 out/
```

`tests/tool/browser_compiler_test.mjs` compares the two code generators.

## How the server works

`server.py` compiles a program to WebAssembly and sends the module back. `runtime.js`
runs it in a worker in the visitor's browser and supplies the C functions that the
standard library calls. Programs never run on the server. In the browser they can print
and allocate up to 256 MB, but have no files and no input, and are stopped after ten
seconds.

## Putting it on the internet

The server listens on your own machine only, unless you pass `--host`. The compiler reads
text from strangers, so before opening it up:

- run it as a user, or in a container, that can reach nothing of value;
- put a web server in front for HTTPS and to limit requests per visitor.

Each compilation is limited to 64 KB of source, ten seconds and 2 GB of memory, and four
run at once. The memory limit does not work on Windows and macOS.
