# Finding bugs

What to do when a program compiles but does the wrong thing.

## Run a debug build

`anvil run`, `anvil test` and `anvil build` make debug builds unless you pass `--release`. A
debug build stops at the first index out of bounds, null pointer or division by zero. This
program follows a list one step too far:

```anvil
module crash

Node :: struct {
    value: i32
    next: ^Node
}

last :: fn(n: ^Node) -> i32 {
    while cast(usize, n) != 0 {
        n = n^.next
    }
    return n^.value
}

main :: fn() -> i32 {
    node: Node
    return last(&node)
}
```

```console
$ anvil run crash.anv
panic: null pointer used
  at crash.last (crash.anv:12:12)
  at main (crash.anv:17:12)
```

The first line says what happened, and the lines below it where, innermost first. The fix
belongs in `last`, which should stop at the node whose `next` is null.

A release build leaves the checks out. Without them this program has undefined behaviour,
and it may even seem to work. If something goes wrong in a release build only, run the debug
build on the same input first.

## Add checks of your own

`std.panic` stops the program when something you rely on is not true. It works in release
builds too, where it prints the message without the trace.

```anvil
module checked

use std.panic

average :: fn(sum: i32, count: i32) -> i32 {
    panic.assert(count > 0, "average of nothing")
    return sum / count
}
```

Use it for mistakes in the program. For things that happen to correct programs, such as a
missing file, return a [`choice`](GUIDE.md#choices-and-match).

## Step through it

Debug builds carry debug information that `gdb` and `lldb` understand. The program is in
`build/`, under the name of the project or the file.

```console
$ anvil build crash.anv
$ gdb build/crash
(gdb) break crash.anv:12
(gdb) run
(gdb) print n
$1 = (struct Node *) 0x0
(gdb) backtrace
#0  crash.last (n=0x0) at crash.anv:12
#1  0x0000555555555340 in main () at crash.anv:17
```

The same in `lldb`:

```console
$ lldb build/crash
(lldb) breakpoint set -f crash.anv -l 12
(lldb) run
(lldb) frame variable
(Node *) n = NULL
```

Pointers are written the debugger's way, so it is `print *n`, not `print n^`. A `choice`
shows as its case and payloads.

Debuggers are tested on Linux and macOS. On Windows, Anvil writes debug information in
Microsoft's format, but no debugger has been tested with it.

## Look at what the compiler sees

When you cannot tell what a line means, ask for the compiler's intermediate form of it. It
spells out every copy, conversion and address:

```console
$ anvilc --emit=mir crash.anv
```

[The command reference](CLI.md#output-of---emit) lists the other forms.

## What is not checked

These are undefined behaviour in every build, as in C: using memory after `mem.free`,
freeing it twice, using a pointer to a variable of a function that has returned, and going
outside an array through a pointer, which carries no length. If the operating system notices,
the program stops with a trace. Slices do carry a length, so pass `[]T` rather than `^T` when
there is more than one.
