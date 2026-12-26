---
title: Playground
description: Write and run Anvil in the browser. Nothing to install.
template: splash
tableOfContents: false
crumbs: []
---

<div><anvil-playground></anvil-playground></div>

<noscript>The playground needs JavaScript.</noscript>

## What it can do

Programs are compiled and run in your browser, and nothing you type is sent anywhere. **Copy
link** makes a link that holds the whole program. Ctrl+Enter runs it, and Shift+Tab leaves
the editor.

The whole [standard library](/reference/stdlib/) is there, with the checks of
[`--checks`](/reference/cli/) on, so that a mistake such as an index out of bounds names its
line. A program can use up to 256 MB of memory. It has no files and no input, only the most
common C functions, and is stopped after ten seconds.

## How it works

The compiler written in Anvil runs here as WebAssembly. Behind it is a small code generator
in JavaScript in place of LLVM, so programs run slower than the ones you
[build yourself](/learn/install/). [Its README](https://github.com/divinepablo/ai-language/blob/main/playground/README.md)
has the details.
