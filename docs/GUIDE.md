# Using Anvil

A practical, example-led guide to writing Anvil programs.

**How this fits with the other documents.** This guide teaches you how to *use*
the language, in the order you are likely to need it. It is deliberately not the
specification:

| If you want…                                             | Read                                               |
| -------------------------------------------------------- | -------------------------------------------------- |
| a first look, in half an hour                            | [TOUR.md](TOUR.md)                                 |
| to translate what you know from C                        | [COMING_FROM_C.md](COMING_FROM_C.md)               |
| to learn the language and get things done                | **this guide**                                     |
| the exact grammar, precedence table, and typing rules    | [LANGUAGE_REFERENCE.md](../LANGUAGE_REFERENCE.md)  |
| why the language is the way it is                        | [DECISIONS.md](../DECISIONS.md)                    |
| how the compiler is built internally                     | [ARCHITECTURE.md](../ARCHITECTURE.md)              |
| the project's roadmap and phase plan                     | [PROJECT_BRIEF.md](PROJECT_BRIEF.md)               |

**Status.** Every complete program in this guide is extracted and type-checked
by the test suite on every build (`docs.guide_examples`), so a language change
that breaks an example fails the build rather than quietly rotting the docs.
Anvil is a young language: §12 lists the rough edges you will actually hit, and
§13 lists what is deliberately missing. Both are honest.

---

## Table of contents

1. [Getting started](#1-getting-started)
2. [Working with the compiler](#2-working-with-the-compiler)
3. [Declarations: `:`, `:=`, and `::`](#3-declarations)
4. [Lines, blocks, and the cuddled `else`](#4-lines-blocks-and-the-cuddled-else)
5. [Numbers, `bool`, and conversions](#5-numbers-bool-and-conversions)
6. [Control flow](#6-control-flow)
7. [Functions and function pointers](#7-functions-and-function-pointers)
8. [Structs, choices, arrays](#8-structs-choices-arrays)
9. [Pointers, memory, strings](#9-pointers-memory-strings)
10. [Modules and the standard library](#10-modules-and-the-standard-library)
11. [Calling C](#11-calling-c)
12. [Rough edges and gotchas](#12-rough-edges-and-gotchas)
13. [Not in v1](#13-not-in-v1)

---

## 1. Getting started

Build the compiler first — see [README.md](../README.md#building)
for prerequisites and the exact commands. That gives you `anvil`, the command
you will use every day, in `build/compiler/`, next to the compilers it runs. Put that
directory on your `PATH`, then:

```console
$ anvil new hello
$ cd hello
$ anvil run
Hello from Anvil!
$ anvil test
ok    greeting_test.test_greeting

1 passed, 0 failed
```

`src/main.anv` is the program and `tests/` holds its tests. `anvil help` lists
everything else.

A project is optional. A single file works too. Save this as `hello.anv`:

```anvil
module hello

use std.io

main :: fn() -> i32 {
    io.println("Hello from Anvil!")
    return 0
}
```

Compile and run it:

```console
$ anvil run hello.anv
Hello from Anvil!
```

Three things are already visible:

- **Every file declares a module.** `module hello` must be the first
  declaration. The module name must match the file's path when another file
  imports it (§10).
- **`use std.io` imports a module**, and the *last segment* of the path becomes
  the name you call it through — `io.println`, not `std.io.println`.
- **`main` returns `i32`**, which becomes the process exit code. A `main`
  returning nothing is also legal.

Anvil's entry point is an ordinary function using the platform C calling
convention, which is why linking works through a normal C toolchain and why
calling into C needs no glue (§11).

---

## 2. Working with the compiler

### The `anvil` command

| Command                    | What it does                                                  |
| -------------------------- | ------------------------------------------------------------- |
| `anvil new <name>`         | create a project: manifest, `src/main.anv`, one test          |
| `anvil run [file]`         | compile and run; arguments for the program go after `--`      |
| `anvil test [file]`        | run every test; `--filter <text>` picks some by name          |
| `anvil check [file]`       | report errors without building                                |
| `anvil build [file]`       | write the executable to `build/`; `--release` optimizes it    |
| `anvil fmt [paths]`        | rewrite files in the standard layout; `--check` only reports  |
| `anvil watch [command]`    | repeat `check` (the default), `run` or `test` on every save   |
| `anvil repl`               | try expressions and declarations a line at a time             |
| `anvil doc`                | write a reference page for the project and `std`              |
| `anvil explain <code>`     | explain an error code such as `E0300`                         |

Commands work from any directory inside the project. They exit with 0 for
success, 1 for failure (an error, a failed test, an unformatted file) and 2 for
wrong usage, except that `anvil run` returns the program's own exit code.

**Tests** are functions named `test_...` that take nothing and return nothing.
They can sit in any file, next to the code they test or under `tests/`:

```anvil
module doubling

use std.testing

double :: fn(x: i64) -> i64 {
    return x * 2
}

test_double :: fn() {
    testing.expect_eq(double(21), 42, "double(21)")
    testing.expect(double(0) == 0, "zero stays zero")
}
```

A failed check is reported and the test carries on. Each test runs in its own
process, so a crash fails that test and not the run.

**Formatting** has no settings. `anvil fmt` fixes indentation, spacing, blank
lines and the alignment of trailing comments. Where lines break is up to you.

**The manifest**, `anvil.toml`, marks the project's root:

```toml
[package]
name = "hello"
entry = "src/main.anv"        # optional; this is the default

[dependencies]
shapes = { path = "../shapes" }
units = { git = "https://example.com/ana/units.git", rev = "v1.0.0" }
```

A dependency is another directory with an `anvil.toml`, or a Git repository that has one
at its root ([PACKAGES.md](PACKAGES.md)). The modules in its
source directory can be imported with `use`, and so can those of its own
dependencies.

`anvil watch run` waits for the program to finish before it looks for changes,
so stop a server or a game yourself.

### When a program goes wrong

`anvil run`, `anvil test` and `anvil build` make debug builds unless you pass
`--release`. A debug build stops at the first index out of bounds, null pointer or
division by zero, and says how it got there:

```
panic: index 7 is out of bounds; the length is 3
  at scores.sum (src/scores.anv:9:18)
  at main (src/main.anv:14:5)
```

Other crashes, such as using freed memory, show the same trace when the operating
system notices them. `use std.panic` gives you `panic.assert(ok, "message")` and
`panic.panic("message")` for checks of your own. These also work in release builds,
where they print the message without a trace.

Debug builds work with `gdb` and `lldb`. The program is in `build/`:

```console
$ gdb build/scores
(gdb) break scores.anv:9
(gdb) run
(gdb) print total
```

A `choice` shows as its case and payloads: `{case = Rect, as = {Rect = {w = 3, h = 4}}}`.

### Trying things out

`anvil repl` shows the value of what you type. Inside a project it can import the
project's modules.

```
> use std.str
> str.eq("a", "b")
false  # bool
> square :: fn(n: i32) -> i32 { return n * n }
> x := square(12)
> x
144  # i32
```

Entering a name again replaces what it meant. A crash ends the entry, not the session.

### Documenting code

The comment lines directly above a declaration are its documentation. A comment below
the `module` line, followed by a blank line, describes the module.

```anvil
module temperature

# Converting between scales.

# Degrees Fahrenheit for `celsius` degrees.
#
#     temperature.fahrenheit(100.0)  # 212.0
fahrenheit :: fn(celsius: f64) -> f64 {
    return celsius * 1.8 + 32
}
```

Editors show the text when you point at the name. `anvil doc` collects everything in
your project, its dependencies and the standard library into `build/doc/index.html`, one
page with a search box that works offline. Text in backquotes is code, and becomes a link
when it names a declaration. Lines indented by four spaces are a code example, and lines
starting with `- ` are a list. Only names marked `pub` are listed. `anvil doc --std` documents the standard library alone.

### The compiler, `anvilc`

`anvil` runs the compiler for you. There are two that do the same: `anvilc`, and
`anvilc1`, which is written in Anvil and is the one `anvil` uses. Used directly, either
compiles and links one program:

```powershell
anvilc program.anv -o program.exe
```

When you only want to know whether the code is valid, skip code generation
entirely. This is much faster and is what the editor integration uses:

```powershell
anvilc --check program.anv
```

`anvilc` can also show you its own intermediate forms, which is the fastest way
to understand what a program *means* rather than what it says:

| Flag                | Shows                                                         |
| ------------------- | ------------------------------------------------------------- |
| `--emit=ast`        | the parse tree, as S-expressions                              |
| `--emit=mir`        | the target-independent mid-level IR — readable, and the best way to see what your code lowers to |
| `--emit=llvm-ir`    | LLVM IR, after optimization at the chosen `-O` level          |
| `--emit=asm`        | native assembly                                               |
| `--emit=obj`        | an object file, without linking                               |

Other flags worth knowing:

- `-O0` … `-O3` — optimization level, default `-O0`.
- `--target=<triple>` — cross-compile (§10 of the README, and
  [ARCHITECTURE.md](../ARCHITECTURE.md#cross-compilation)); `--print-targets`
  lists what your build supports.
- `-g` — include debug info; `--checks` — the checks of a debug build.
- `-Xlink <arg>` — pass a flag straight through to the linker.
- `--diagnostics=json` — machine-readable diagnostics, for tooling.

A useful habit: when a type error confuses you, run `--emit=mir` on a reduced
version of the function. MIR makes implicit work (copies, casts, bounds
arithmetic) explicit.

---

## 3. Declarations

Anvil has one declaration shape — **the name always comes first**, and the token
after it tells you what kind of declaration this is:

```anvil
count: i32 = 10      # typed variable, explicit initializer
count: i32           # typed variable, zero-initialized
count := 10          # variable, type inferred from the initializer
LIMIT :: 512         # compile-time constant
Point :: struct { }  # type definition
main  :: fn() { }    # function definition
```

The rules that follow from this:

- **`:` means "has this type".** With no initializer, the variable is
  **zero-initialized** — not undefined. Reading it is well-defined.
- **`:=` infers the type** from the right-hand side.
- **`::` binds a compile-time constant.** Types and functions are just
  constants bound to a type or a function, which is why they use the same
  token. A `::` initializer must be a constant expression, and `::` is
  **top-level only** — inside a function you will get:

  ```
  error[E0105]: constant declarations ('name :: value') are only allowed at the top level
  ```

  Use `:=` for a local that never changes.

Variables are mutable; there is no `let`/`mut` distinction. Constants bound with
`::` are immutable.

**Shadowing** is allowed in a nested block, but not twice in the same scope:

```anvil
module shadowing

f :: fn() -> i32 {
    x := 1
    if true {
        x := 2      # a different, inner x
        x += 1
    }
    return x        # still 1
}
```

Declaring `x` twice in *one* scope is an error, and the compiler points at both:

```
error[E0202]: redeclaration of 'x'
note: previous declaration of 'x' here
```

---

## 4. Lines, blocks, and the cuddled `else`

**Statements end at the end of a line.** There are no required semicolons. A
newline ends a statement only when the line could sensibly end there, so
expressions continue naturally across lines:

```anvil
module continuation

f :: fn(a: i32, b: i32, c: i32) -> i32 {
    total := a +
             b +
             c
    return total
}
```

The line ends with `+`, so the statement keeps going. The same applies after a
comma or an open bracket.

**The one consequence that will bite you:** because a `}` can end a statement, an
`else` on its own line is a new statement — and an error. Braces must be
cuddled:

```anvil
module cuddled

f :: fn(x: bool) -> i32 {
    if x {
        return 1
    } else {          # correct: same line as the closing brace
        return 2
    }
}
```

Writing `}` and `else` on separate lines gives you a precise complaint:

```
error[E0102]: 'else' must sit on the same line as the preceding '}'
```

Opening braces follow the same rule — they go on the line of the thing they
open, never on a line of their own.

Conditions take **no parentheses**, and braces are **always required**:
`if x > 0 { … }`, never `if (x > 0)` and never a brace-less body.

A `;` is accepted as an explicit statement terminator if you want two statements
on one line, but it is not idiomatic.

---

## 5. Numbers, `bool`, and conversions

The primitive types are the fixed-width ones you would expect — `i8 i16 i32
i64`, `u8 u16 u32 u64`, `f32 f64`, `bool` — plus `usize`/`isize`, which are
pointer-width and therefore **differ by target** (64-bit on a typical desktop,
32-bit on wasm32).

### There are no implicit conversions

This is the rule that most shapes day-to-day Anvil code. Operands must match
*exactly*:

```anvil
module no_implicit

f :: fn() -> i64 {
    a: i32 = 1
    b: i64 = 2
    return cast(i64, a) + b     # the cast is mandatory
}
```

Without the cast you get:

```
error[E0301]: operator '+' requires matching numeric operands, found 'i32' and 'i64'
```

`cast(T, expr)` is the *only* conversion form. It covers numeric↔numeric,
pointer↔pointer, and pointer↔`usize`/`isize`. Anything else — a struct to an
integer, say — is rejected.

### Literals are the exception

Integer and float literals adapt to the type the context expects, provided the
value fits:

```anvil
module literals

f :: fn() {
    small: u8 = 255       # fits, fine
    tiny:  i8 = -128      # fits exactly, fine
    big:   i64 = 1        # literal becomes i64
    ratio: f64 = 1        # integer literal in a float context
}
```

If it does not fit, you are told so rather than silently truncated:

```
error[E0302]: integer literal does not fit in type 'u8'
```

With no context to guide them, integer literals default to `i32`, float literals
to `f64`, and character literals to `u8`. Named `::` constants behave like
literals here, so a constant can be used at several widths.

### `bool` is not a number

Conditions must be exactly `bool`. `if 1 { }` is an error, and so is
`1 && 2`. Compare explicitly: `if n != 0 { }`.

---

## 6. Control flow

`if` / `else if` / `else`, `while`, and a range-based `for`:

```anvil
module control

use std.io

classify :: fn(n: i32) -> i32 {
    if n < 0 {
        return -1
    } else if n == 0 {
        return 0
    }
    return 1
}

main :: fn() -> i32 {
    # for runs over a half-open range: 1, 2, ... 9
    total := 0
    for i in 1..10 {
        if i % 3 == 0 {
            continue
        }
        if i > 8 {
            break
        }
        total += i
    }

    # while, for everything the for-range shape does not cover
    countdown := 3
    while countdown > 0 {
        countdown -= 1
    }

    io.print("total = ")
    io.println_i64(cast(i64, total))
    return classify(total)
}
```

`for i in a..b` is **half-open** — it includes `a` and excludes `b` — and `i` is
a fresh variable scoped to the loop. The bound is evaluated once, before the
loop starts.

Both range bounds must be the **same integer type**, and literals do not adapt
here. Iterating up to a `usize` length therefore needs an explicit start:

```anvil
module usize_range

f :: fn(s: str) -> i32 {
    n := 0
    for i in cast(usize, 0)..s.len {
        n += 1
    }
    return n
}
```

Writing `for i in 0..s.len` instead gets you:

```
error[E0301]: for-range bounds must be integers of the same type
```

This is a known rough edge, not a deep rule — see §12.

---

## 7. Functions and function pointers

A function is a `::` constant bound to `fn`. Parameters are `name: Type`, and
the return type follows `->`; omitting `->` means the function returns nothing.

```anvil
module functions

use std.io

# Recursion is unremarkable.
factorial :: fn(n: u64) -> u64 {
    if n <= 1 {
        return 1
    }
    return n * factorial(n - 1)
}

# No '->': returns nothing.
announce :: fn(label: str) {
    io.print(label)
    io.newline()
}

main :: fn() -> i32 {
    announce("factorials")
    io.println_i64(cast(i64, factorial(10)))
    return 0
}
```

A function with a declared return type must return on **every** path. The check
is deliberately conservative — an `if` without an `else` does not count as
covering all paths, even when you can see that it does:

```
error[E0400]: function 'f' must return a value on all paths
```

### Function pointers

Naming a function without calling it yields a function pointer, whose type is
written `fn(T, U) -> R`. This is how you parameterize behaviour in v1 — there
are no closures, so a function pointer captures nothing:

```anvil
module callbacks

use std.io

add :: fn(a: i32, b: i32) -> i32 {
    return a + b
}

multiply :: fn(a: i32, b: i32) -> i32 {
    return a * b
}

combine :: fn(op: fn(i32, i32) -> i32, x: i32, y: i32) -> i32 {
    return op(x, y)
}

main :: fn() -> i32 {
    chosen := add
    io.println_i64(cast(i64, combine(chosen, 3, 4)))
    io.println_i64(cast(i64, combine(multiply, 3, 4)))
    return 0
}
```

Argument type errors point at the parameter that set the expectation:

```
error[E0300]: argument 1 to 'combine': expected 'fn(i32, i32) -> i32', found 'bool'
note: parameter declared here
```

---

## 8. Structs, choices, arrays

### Structs

A struct is a nominal product type with C-compatible layout. Fields are
separated by newlines (or commas, if you want a one-liner):

```anvil
module structs

use std.io

Point :: struct {
    x: i32
    y: i32
}

Rect :: struct {
    min: Point
    max: Point
}

area :: fn(r: Rect) -> i32 {
    return (r.max.x - r.min.x) * (r.max.y - r.min.y)
}

main :: fn() -> i32 {
    # Fields you do not mention are zero-initialized.
    box := Rect{ max: Point{ x: 6, y: 8 } }

    io.print("area = ")
    io.println_i64(cast(i64, area(box)))
    return 0
}
```

Structs are **true value types**. Passing one to a function copies it, assigning
one copies it, and returning one copies it out. A callee that mutates its
parameter cannot affect the caller:

```anvil
module value_semantics

Point :: struct {
    x: i32
    y: i32
}

try_to_clobber :: fn(p: Point) {
    p.x = 9999          # only touches the callee's copy
}

mutate_through_pointer :: fn(p: ^Point) {
    p^.x = 42           # this one is visible to the caller
}

main :: fn() -> i32 {
    p := Point{ x: 1, y: 2 }
    try_to_clobber(p)           # p.x is still 1
    mutate_through_pointer(&p)  # now p.x is 42
    return p.x
}
```

Pass `^Point` when you want mutation or want to avoid the copy.

A struct may contain itself only **through a pointer**. A by-value cycle is
rejected (`error[E0308]: struct 'A' contains itself by value`).

### Choices and `match`

A `choice` is a tagged union — a discriminant plus per-case payload. Construct a
value by naming the case on the type; inspect it with `match`:

```anvil
module choices

use std.io

Shape :: choice {
    Circle(radius: i32)
    Rect(w: i32, h: i32)
    Empty
}

area :: fn(s: Shape) -> i32 {
    result := 0
    match s {
        Circle(r)  -> { result = 3 * r * r }
        Rect(w, h) -> { result = w * h }
        Empty      -> { result = 0 }
    }
    return result
}

main :: fn() -> i32 {
    shapes_total := area(Shape.Rect(4, 2)) + area(Shape.Circle(1)) + area(Shape.Empty)
    io.println_i64(cast(i64, shapes_total))
    return shapes_total
}
```

The rules worth memorizing:

- **Construction**: `Shape.Circle(2)` for a case with a payload, `Shape.Empty`
  for one without. Calling an empty case, or failing to call a payload case, is
  an error that tells you which form to use.
- **Patterns use the bare case name** — `Circle(r)`, not `Shape.Circle(r)` — and
  the binders are new variables scoped to that arm. The number of binders must
  match the payload exactly, or you may bind none at all (`Circle -> { }`) to
  ignore it.
- **Exhaustiveness is enforced.** Cover every case, or add a `_` arm. A
  `match` on integers *always* needs `_`, since the compiler cannot know you
  listed every possible value:

  ```
  error[E0403]: match on integers requires a '_' arm
  ```

- Typos in case names get suggestions:
  `error[E0203]: 'Circel' is not a case of 'Shape'; did you mean 'Circle'?`

`match` is a statement, not an expression — assign into a variable from inside
the arms, as above.

### Arrays

`[N]T` is a fixed-size array and a value type. The size must be a constant
expression:

```anvil
module arrays

use std.io

SIZE :: 4

main :: fn() -> i32 {
    # Zero-initialized, like every declaration without an initializer.
    values: [SIZE]i32
    values[0] = 5
    values[1] = 3
    values[2] = 9
    values[3] = 1

    # Insertion sort, in place.
    i := 1
    while i < SIZE {
        current := values[i]
        j := i
        while j > 0 && current < values[j - 1] {
            values[j] = values[j - 1]
            j -= 1
        }
        values[j] = current
        i += 1
    }

    for k in 0..SIZE {
        io.print_i32(values[k])
    }
    io.newline()
    return 0
}
```

Indexing out of range is **undefined behaviour**, exactly as in C. Debug builds stop
with a message when it happens (§2); release builds do not check.

---

## 9. Pointers, memory, strings

### Pointers

The pointer type is `^T`, address-of is `&x`, and dereference is **postfix**
`p^`. Postfix placement is what makes chains readable without parentheses:

```anvil
module pointers

Node :: struct {
    value: i32
    next: ^Node
}

f :: fn(n: ^Node) -> i32 {
    # Compare with C's (*(*n).next).value
    return n^.next^.value
}
```

Pointer arithmetic works as in C — `p + n` advances by `n` elements, scaled by
the pointee size — and `p[i]` means `(p + i)^`.

**There is no `null` literal.** Make a null pointer by casting from `usize`, and
test one the same way:

```anvil
module nullable

Node :: struct {
    value: i32
    next: ^Node
}

empty :: fn() -> ^Node {
    return cast(^Node, cast(usize, 0))
}

is_null :: fn(n: ^Node) -> bool {
    return cast(usize, n) == 0
}
```

Note the double cast on the way out: integer-to-pointer casts go through
`usize`, so `cast(^Node, 0)` is rejected (`invalid cast from 'i32' to '^Node'`).

### Manual memory

There is no garbage collector. `std.mem` wraps libc:

```anvil
module manual_memory

use std.io
use std.mem

# A growable i32 array. Element size is 4 on every target, so this byte
# arithmetic is portable.
IntVec :: struct {
    data: ^i32
    len: usize
    cap: usize
}

new_vec :: fn() -> IntVec {
    v: IntVec
    v.cap = cast(usize, 4)
    v.data = cast(^i32, mem.alloc(v.cap * sizeof(i32)))
    return v
}

push :: fn(v: ^IntVec, value: i32) {
    if v^.len == v^.cap {
        bigger_cap := v^.cap * 2
        bigger := cast(^i32, mem.alloc(bigger_cap * sizeof(i32)))
        mem.copy(cast(^u8, bigger), cast(^u8, v^.data), v^.len * sizeof(i32))
        mem.free(cast(^u8, v^.data))
        v^.data = bigger
        v^.cap = bigger_cap
    }
    v^.data[v^.len] = value
    v^.len += 1
}

release :: fn(v: ^IntVec) {
    mem.free(cast(^u8, v^.data))
    v^.len = cast(usize, 0)
    v^.cap = cast(usize, 0)
}

main :: fn() -> i32 {
    v := new_vec()
    for i in 1..8 {
        push(&v, i * i)
    }

    total := 0
    for i in cast(usize, 0)..v.len {
        total += v.data[i]
    }

    io.print("sum of squares = ")
    io.println_i64(cast(i64, total))      # 140
    release(&v)
    return 0
}
```

Use **`sizeof(T)`** rather than a hand-written byte count. A struct's size
depends on its field layout *and* on the target — `Node` above is 16 bytes on a
64-bit host but 8 on wasm32 — so a literal that happens to be right on your
machine is a portability bug waiting to happen:

```anvil
module sized_allocation

use std.mem

Node :: struct {
    value: i32
    next: ^Node
}

# Correct on every target, because the backend fills in the size.
alloc_node :: fn() -> ^Node {
    return cast(^Node, mem.alloc_zeroed(sizeof(Node)))
}

alloc_nodes :: fn(count: usize) -> ^Node {
    return cast(^Node, mem.alloc_zeroed(count * sizeof(Node)))
}
```

`sizeof(T)` is a `usize` for any `T`, including pointers (`sizeof(^T)` always
equals `sizeof(usize)`), arrays, and slices. Because it is a value rather than a
literal it does not adapt to other integer widths, so `n: i32 = sizeof(i32)` is
an error — `cast` it if you need another type.

If you only need a growable byte buffer, `std.buf` already has one.

### Strings and slices

A slice `[]T` is a two-field header: `.ptr` and `.len`. **`str` is the built-in
name for `[]u8`** — a real string type that carries its length, not a
NUL-terminated pointer.

Both header fields are readable *and writable*, which is how you take a
substring in v1:

```anvil
module strings

use std.io

main :: fn() -> i32 {
    greeting := "hello, anvil"

    io.print("length = ")
    io.println_i64(cast(i64, greeting.len))     # 12

    # Re-slice by hand: "anvil" starts at offset 7.
    tail: str
    tail.ptr = greeting.ptr + 7
    tail.len = greeting.len - 7
    io.println(tail)                            # anvil

    first := greeting[0]                        # 'h', as a u8
    return cast(i32, first) - 104
}
```

> **Watch out:** `use std.str` binds the alias `str` to *the module*, which
> shadows the built-in `str` **type** for the rest of the file — `tail: str`
> then fails with `error[E0204]: 'str' is not a type`. There is no alias-renaming
> syntax in v1, so a file cannot both import `std.str` and write `str` as a
> type annotation. Either skip the import (as above) and let `:=` infer your
> string types, or keep the annotations in a different module from the one
> that calls `std.str` helpers.

String literals are `str`, but they **adapt to `^u8`** wherever a C string is
expected, gaining a NUL terminator. That is why `io.read_file("path.txt")`
works with a literal even though its parameter is `^u8` — one literal form
serves both worlds (§11).

---

## 10. Modules and the standard library

### One file, one module

A module's declared name must match the path used to import it. `use a.b` looks
for `a/b.anv`, searched in this order:

1. the directory of the importing file,
2. the directory of the root file you passed to `anvilc`,
3. each `;`-separated entry of the `ANVIL_PATH` environment variable,
4. the standard library shipped alongside the compiler.

Compilation is **whole-program**: `anvilc` loads the whole import graph and
compiles it as one unit, so declaration order never matters — within a file or
across files — and there are no header files or forward declarations. Cyclic
imports are an error.

Here is a two-file program. The module lives in `shapes/area.anv`:

```anvil file=shapes/area.anv
module shapes.area

pub Shape :: choice {
    Circle(radius: i32)
    Rect(w: i32, h: i32)
    Empty
}

pub of :: fn(s: Shape) -> i32 {
    result := 0
    match s {
        Circle(r)  -> { result = PI * r * r }
        Rect(w, h) -> { result = w * h }
        Empty      -> { result = 0 }
    }
    return result
}

PI :: 3    # close enough, and nobody else's business
```

and the program that uses it in `app.anv` beside the `shapes/` directory:

```anvil file=app.anv
module app

use std.io
use shapes.area

main :: fn() -> i32 {
    total := area.of(area.Shape.Rect(3, 4)) + area.of(area.Shape.Circle(2))
    io.print("total = ")
    io.println_i64(cast(i64, total))      # 24
    return 0
}
```

Compile the *root* file; imports are found automatically:

```powershell
anvilc app.anv -o app.exe
```

Notice that the alias is the **last path segment** — `use shapes.area` gives you
`area`, and qualified names reach everything the module makes public: functions
(`area.of`), types (`area.Shape`), constants, globals, and choice cases
(`area.Shape.Rect(3, 4)`).

### Public and private names

A top-level name is private to its module unless `pub` stands in front of it. Using
`area.PI` in `app.anv` is an error:

```text
error[E0205]: 'PI' is private to module 'shapes.area'
```

- `pub` goes in front of any top-level declaration: a function, an `extern fn`, a type, a
  constant or a variable.
- The fields of a public struct and the cases of a public choice are public too.
- A public function may take or return a private type. Others can then hold such a value,
  and pass it back, but not write the name of its type.
- `main` needs no `pub`, and neither do the `test_` functions that `anvil test` runs.

**One restriction to know:** a *struct literal* cannot be written with a
qualified type name. `point.Point{ x: 1 }` does not parse. Either annotate and
assign fields, or — better — have the owning module make a constructor public:

```anvil file=geom/point.anv
module geom.point

pub Point :: struct { x: i32, y: i32 }

pub make :: fn(x: i32, y: i32) -> Point {
    p: Point
    p.x = x
    p.y = y
    return p
}
```

```anvil file=client.anv
module client

use geom.point

main :: fn() -> i32 {
    p := point.make(1, 2)       # preferred

    q: point.Point              # qualified annotations are fine
    q.x = 5

    return p.x + p.y + q.x      # 8
}
```

### Standard library reference

`anvil doc --std` writes this reference as a searchable page, straight from the source.
The library is deliberately small — memory, strings, basic I/O, and a buffer. Just enough to
write real programs and, eventually, the compiler itself.

#### `std.mem` — allocation

| Signature                                        | Notes                                    |
| ------------------------------------------------ | ---------------------------------------- |
| `alloc(size: usize) -> ^u8`                      | `malloc`. Returns null on failure — check it. |
| `alloc_zeroed(size: usize) -> ^u8`               | `malloc` + zero fill                     |
| `copy(dst: ^u8, src: ^u8, n: usize)`             | `memcpy`                                 |
| `free(p: ^u8)`                                   | libc `free`, re-exported                 |
| `malloc`, `memcpy`, `memset`                     | raw libc bindings, if you want them      |

#### `std.io` — console and files

| Signature                              | Notes                                          |
| -------------------------------------- | ---------------------------------------------- |
| `print(s: str)`                        | writes a `str`, no newline                     |
| `println(s: str)`                      | `print` plus a newline                         |
| `newline()`                            | a single `\n`                                  |
| `print_i32(value: i32)`                | decimal                                        |
| `print_i64(value: i64)`                | decimal, handles the sign                      |
| `print_u64(value: u64)`                | decimal                                        |
| `println_i64(value: i64)`              | decimal plus a newline                         |
| `read_file(path: ^u8) -> ReadResult`   | whole file into fresh memory; **caller frees** `data.ptr` |
| `write_file(path: ^u8, data: str) -> bool` | `true` on success                          |
| `putchar`, `getchar`, `fopen`, `fclose`, `fread`, `fwrite`, `remove` | raw libc bindings |

`ReadResult` is a choice: `Ok(data: str)` or `Err(code: i32)`. This is the
project's error-handling convention — no exceptions, results as tagged unions:

```anvil
module read_a_file

use std.io
use std.mem
use std.str

main :: fn() -> i32 {
    # Annotated, not inferred: these functions take a C string, and a literal
    # only adapts to ^u8 where that is the expected type (see §12).
    path: ^u8 = "guide_demo.tmp"
    if !io.write_file(path, "written by anvil") {
        return 1
    }

    outcome := 2
    match io.read_file(path) {
        Ok(data) -> {
            if str.eq(data, "written by anvil") {
                io.println("roundtrip ok")
                outcome = 0
            }
            mem.free(data.ptr)      # read_file allocated this
        }
        Err(code) -> {
            io.println("read failed")
            outcome = code
        }
    }

    io.remove(path)
    return outcome
}
```

#### `std.str` — string helpers

| Signature                      | Notes                                                 |
| ------------------------------ | ----------------------------------------------------- |
| `eq(a: str, b: str) -> bool`   | byte-wise equality                                    |
| `to_cstr(s: str) -> ^u8`       | NUL-terminated copy for C. **Caller frees.**          |
| `from_cstr(p: ^u8) -> str`     | wraps a C string by scanning for NUL; no copy         |

#### `std.panic` — stopping on purpose

| Signature                                       | Notes                                   |
| ----------------------------------------------- | --------------------------------------- |
| `panic(message: str)`                           | prints the message and a trace, aborts  |
| `assert(ok: bool, message: str)`                | panics unless `ok` holds                |

#### `std.testing` — checks for `anvil test`

| Signature                                       | Notes                                   |
| ----------------------------------------------- | --------------------------------------- |
| `expect(ok: bool, what: str)`                   | fails the test unless `ok` holds        |
| `expect_eq(got: i64, want: i64, what: str)`     | prints both numbers when they differ    |
| `expect_str(got: str, want: str, what: str)`    | prints both strings when they differ    |
| `failed() -> i32`                               | how many checks have failed so far      |

#### `std.buf` — a growable byte buffer

| Signature                              | Notes                                            |
| -------------------------------------- | ------------------------------------------------ |
| `new_buf() -> ByteBuf`                 | `ByteBuf` is `{ data: ^u8, len, cap: usize }`     |
| `push(b: ^ByteBuf, byte: u8)`          | append one byte                                   |
| `push_str(b: ^ByteBuf, s: str)`        | append a `str`                                    |
| `reserve(b: ^ByteBuf, extra: usize)`   | grow capacity for `extra` more bytes              |
| `view(b: ^ByteBuf) -> str`             | a `str` over the contents; invalid after the next push |
| `release(b: ^ByteBuf)`                 | frees the storage                                 |

```anvil
module building_strings

use std.io
use std.buf

main :: fn() -> i32 {
    line := buf.new_buf()
    buf.push_str(&line, "digits: ")
    for d in 0..5 {
        buf.push(&line, cast(u8, 48 + d))
    }
    io.println(buf.view(&line))     # digits: 01234
    buf.release(&line)
    return 0
}
```

---

## 11. Calling C

Declare the foreign function with `extern` and call it. Anvil functions already
use the platform C calling convention, so there is no glue, no header parsing,
and no wrapper layer:

```anvil
module calling_c

use std.io

strlen :: extern fn(s: ^u8) -> usize
abs :: extern fn(n: i32) -> i32

main :: fn() -> i32 {
    io.print("len = ")
    io.println_i64(cast(i64, strlen("anvil")))      # 5

    io.print("abs = ")
    io.println_i64(cast(i64, abs(-7)))              # 7
    return 0
}
```

The string literal passed to `strlen` adapts to `^u8` with a NUL terminator
automatically.

Two rules govern the boundary:

- **No aggregates by value.** An `extern` function may not take or return a
  struct, choice, array, or slice directly — Anvil's internal aggregate calling
  convention is not the platform's C struct ABI. Pass a pointer instead:

  ```
  error[E0309]: extern functions cannot take 'Point' by value; pass a pointer instead
  ```

- **No variadic functions.** An `extern` declaration describes a fixed parameter
  list, so `printf` cannot be declared faithfully. Calling a variadic function
  through a fixed declaration is an ABI mismatch that may work by luck and then
  stop. Use non-variadic entry points — `puts`, `fwrite`, or the `std.io`
  helpers — and build strings with `std.buf` when you need formatting.

Linking extra libraries goes through the linker passthrough:

```powershell
anvilc program.anv -o program.exe -Xlink -lm
```

Going the other way — calling *Anvil* from C — works too, since every
non-`extern` function is exported under a `module.name` symbol, and `main` keeps
its bare name.

---

## 12. Rough edges and gotchas

Honest list of things that will cost you time, and what to do about each.

| What happens                                                      | Why                                                                                 | What to do                                            |
| ----------------------------------------------------------------- | ----------------------------------------------------------------------------------- | ----------------------------------------------------- |
| `for i in 0..s.len` is rejected                                   | range bounds must be the *same* integer type, and literals do not adapt here        | `for i in cast(usize, 0)..s.len`                      |
| `cast(^T, 0)` is rejected                                         | integer→pointer casts go through pointer-width types                                | `cast(^T, cast(usize, 0))`                            |
| `}` and `else` on separate lines                                  | a `}` ends a statement, so a lone `else` starts a new one                           | cuddle it: `} else {`                                 |
| `K :: 5` inside a function                                        | `::` constants are top-level only in v1                                             | use `:=`                                              |
| `point.Point{ x: 1 }` does not parse                              | qualified struct literals are not supported                                         | export a constructor from the owning module           |
| a hard-coded allocation size works on your machine, breaks on another | struct size depends on layout *and* target                                        | always `sizeof(T)`, never a literal byte count        |
| `n: i32 = sizeof(i32)` is rejected                                | `sizeof` yields a `usize` value, and values do not adapt the way literals do         | `cast(i32, sizeof(i32))`                              |
| `printf` behaves oddly or crashes                                 | variadic FFI is not supported; a fixed declaration mismatches the real ABI          | use `puts`/`fwrite`/`std.io`                          |
| `if 1 { }` is rejected                                            | conditions must be exactly `bool`                                                   | `if n != 0 { }`                                       |
| a `match` on integers is rejected despite listing every value     | integer exhaustiveness is not provable                                              | add a `_` arm                                         |
| `usize` constant above 2³²−1 misbehaves when cross-compiling      | type checking is target-independent, so `usize` literals are checked against 64 bits | avoid huge `usize` constants in portable code         |
| an index past the end of an array silently corrupts memory        | release builds have no bounds checks, by design                                     | run a debug build, which stops and says where         |
| a file with no `main` fails to link                               | linking an executable needs an entry point                                          | use `--check` or `--emit=obj` for library-only files  |
| `tail: str` fails after `use std.str`                             | the alias `str` names the module and shadows the built-in `str` type                 | drop the import and infer with `:=`, or split the file |
| a `str` variable is rejected where `^u8` is expected              | literals adapt at the literal itself, so `p := "x"` is a `str` permanently           | annotate: `p: ^u8 = "x"`, or `std.str.to_cstr(s)`     |

The compiler tries hard to be specific. Typos get suggestions
(`did you mean 'count'?`), likely fixes are spelled out under `help`, and errors that
involve two places show both:

```
error[E0202]: redeclaration of 'count'
  --> demo.anv:5:5
   |
 5 |     count := 2
   |     ^~~~~
   = help: to change the existing variable, use '=' instead of ':='
note: previous declaration of 'count' here
  --> demo.anv:4:5
   |
 4 |     count := 1
   |     ^~~~~
```

The code in brackets is stable. `anvilc explain E0202` prints a longer explanation
with a wrong and a corrected program, and [DIAGNOSTICS.md](../DIAGNOSTICS.md) lists
every code.

---

## 13. Not in v1

These are deliberately absent so the language stays finishable. They are
possible future extensions, not oversights:

- garbage collection — memory is manual
- generics and templates
- operator overloading
- exceptions and unwinding — errors are values (`choice`-based results)
- closures and lambdas that capture — plain function pointers instead
- async and coroutines
- a large standard library
- private fields in a public struct
- bounds checking in release builds, variadic FFI, `null` as a literal

### Where to look next

- [LANGUAGE_REFERENCE.md](../LANGUAGE_REFERENCE.md) — the precise grammar,
  precedence table, and typing rules.
- [README.md](../README.md) — building the compiler, the full CLI, and
  cross-compiling to wasm32.
- `tests/golden/` — small, complete, working programs that the suite runs on
  every build; a good source of patterns.
- `stdlib/std/` — the standard library is written in Anvil, so it doubles as
  readable example code.
