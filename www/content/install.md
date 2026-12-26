---
title: Install Anvil
description: Download Anvil for Linux, macOS or Windows, and run your first program.
---

To try the language before you install it, use the **Run** buttons in
[the tour](/learn/tour/). They need nothing but this page.

## Get Anvil

<!-- include README.md#installing -->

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

## Build it yourself

```console
$ git clone https://github.com/divinepablo/ai-language anvil
$ cd anvil
```

<!-- include README.md#building -->

The programs find each other and the standard library where they were built, so leave them
there and put `build/compiler` on your `PATH`.
