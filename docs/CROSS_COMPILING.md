# Compiling for other systems

Every Anvil compiler can generate code for every target it was built with. You need no
second compiler, only a linker for the target.

```console
$ anvilc --print-targets
```

This lists the architectures. A target is written as a *triple*: architecture, vendor and
system, such as `aarch64-unknown-linux-gnu`. Without `--target` you get the machine you are
on. `anvil` has no option for this, so use `anvilc` directly.

## WebAssembly

WebAssembly works out of the box where `wasm-ld` is installed. It comes with LLVM.

```anvil
module answer

log :: extern fn(n: i32)

main :: fn() -> i32 {
    log(42)
    return 0
}
```

```console
$ anvilc --target=wasm32-unknown-unknown answer.anv -o answer.wasm
```

There is no operating system underneath, and no C library. Every `extern` function becomes
an import from `env`, for whoever loads the module to supply, and `main` is an export. In
Node:

```js
import { readFileSync } from 'node:fs';

const { instance } = await WebAssembly.instantiate(readFileSync('answer.wasm'), {
  env: { log: (n) => console.log(n) },
});
instance.exports.main(); // prints 42
```

The standard library calls C, so a program with `use std.io` imports `putchar` and others.
[`playground/runtime.js`](../playground/runtime.js) supplies them in JavaScript, memory
included. It is what runs the examples on the website.

## Other systems

`anvilc` links through a C compiler, because that knows where the system's libraries are. For
another system, name one that targets it:

```console
$ ANVIL_CC=aarch64-linux-gnu-gcc anvilc --target=aarch64-unknown-linux-gnu hello.anv -o hello
```

Or stop before linking, and link where you have the tools:

```console
$ anvilc --target=aarch64-unknown-linux-gnu --emit=obj hello.anv -o hello.o
```

The test suite covers x86-64 Linux and Windows, ARM64 macOS and wasm32. For other targets
the compiler generates code, but nobody has tried the result.

## Writing portable code

- Use `sizeof(T)` and never a number. A struct with a pointer in it has another size on
  wasm32, where pointers have 32 bits.
- `usize` has 32 bits there as well. The compiler checks literals against 64, so a constant
  that is too large for the target is cut off without an error.
- There is no conditional compilation. When something has to differ, put it in a module, and
  choose which directory holds that module with `ANVIL_PATH`. The self-hosted compiler does
  this for [each operating system](../self-host/README.md).
