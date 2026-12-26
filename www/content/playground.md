---
title: Playground
description: Run Anvil in the browser, on this site or on your own machine.
---

## On this site

Complete programs on this site have a **Run** button. They were compiled when the site was
built, and run in your browser. Try it:

```anvil
module collatz

use std.io

main :: fn() -> i32 {
    n: i64 = 27
    while n != 1 {
        io.print_i64(n)
        io.print(" ")
        if n % 2 == 0 {
            n = n / 2
        } else {
            n = 3 * n + 1
        }
    }
    io.println("1")
    return 0
}
```

## With an editor

To change a program and run it again there has to be a compiler, which this site does not
have. The playground is a page with one. After [building Anvil](/learn/install/), start it in
the repository:

```console
$ python3 playground/server.py
Anvil playground: http://127.0.0.1:8000/
```

It has the examples of the tour, shows errors with links into the program, and makes links
that hold a whole program. [Its README](https://github.com/divinepablo/ai-language/blob/main/playground/README.md)
explains how it works and what to look out for when you put it on the internet.
