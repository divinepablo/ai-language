---
title: Install Anvil
description: Build Anvil on Linux, macOS or Windows, and run your first program.
---

There are no ready-made downloads yet, so you build Anvil from its source. Most of the time
goes into fetching LLVM, which is about 2 GB. To try the language before that, use the
**Run** buttons in [the tour](/learn/tour/). They need nothing but this page.

## Get the source

```console
$ git clone https://github.com/divinepablo/ai-language anvil
$ cd anvil
```

## Build it

<!-- include README.md#building -->

## Put it on your path

The programs find each other and the standard library where they were built, so leave them
there and add the directory to your `PATH`. On Linux and macOS, put this in your shell's
startup file:

```console
$ export PATH="$HOME/anvil/build/compiler:$PATH"
```

On Windows, add `build\compiler` to `Path` under *Edit environment variables for your account*.

## Say hello

```console
$ anvil new hello
$ cd hello
$ anvil run
Hello from Anvil!
```

If you see the greeting, everything works. If `anvil` complains that it found no usable
linker, see E0601.

Now [set up your editor](/guides/editors/), or go straight to [the tour](/learn/tour/).
