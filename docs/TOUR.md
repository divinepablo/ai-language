# A tour of Anvil

Anvil in about half an hour, for people who have programmed before. Each stop is a
whole program with its real output, so you can paste it into a file and change things.
Every program here is compiled and run by the test suite.

You need the `anvil` command on your `PATH`
([how to install it](../README.md#installing)). Save a program under its
module's name and run it:

```console
$ anvil run hello.anv
```

If you know C, keep [Coming from C](COMING_FROM_C.md) open next to this page.

1. [Hello](#1-hello)
2. [Names and values](#2-names-and-values)
3. [Control flow](#3-control-flow)
4. [Structs](#4-structs)
5. [Choices](#5-choices)
6. [Arrays, slices and strings](#6-arrays-slices-and-strings)
7. [Pointers](#7-pointers)
8. [Memory](#8-memory)
9. [Modules](#9-modules)
10. [Calling C](#10-calling-c)
11. [A real program](#11-a-real-program)

## 1. Hello

```anvil
module hello

use std.io

main :: fn() -> i32 {
    io.println("Hello from Anvil!")
    return 0
}
```

```text output
Hello from Anvil!
```

Every file starts by naming its module. `use std.io` makes that module available as
`io`. The number `main` returns is the program's exit code. Statements end with the
line, so there are no semicolons, and comments start with `#`.

## 2. Names and values

The name always comes first, and what follows says what it is.

```anvil
module names

use std.io

LIMIT :: 100  # a constant, known when compiling

add :: fn(a: i32, b: i32) -> i32 {
    return a + b
}

main :: fn() -> i32 {
    count := 3          # a variable; its type is worked out
    total: i32          # a variable with a type; it starts as zero
    total = add(count, 4)
    total += LIMIT
    io.print_i32(total)
    io.newline()

    big: i64 = 5_000_000_000
    io.println_i64(big + cast(i64, total))
    return 0
}
```

```text output
107
5000000107
```

Integers are `i8` to `i64` and `u8` to `u64`, plus `usize` for sizes. Floats are `f32`
and `f64`. Anvil never converts between them for you: `cast(i64, total)` says it in the
program. Literals are the exception, and take the type they are needed as.

**Try it**: remove the `cast` and read the error.

## 3. Control flow

```anvil
module control

use std.io

main :: fn() -> i32 {
    for i in 1..16 {  # 1 to 15
        if i % 15 == 0 {
            io.println("FizzBuzz")
        } else if i % 5 == 0 {
            io.println("Buzz")
        } else if i % 7 == 0 {
            io.println("(lucky)")
        }
    }

    n := 27
    steps := 0
    while n != 1 {
        if n % 2 == 0 {
            n = n / 2
        } else {
            n = 3 * n + 1
        }
        steps += 1
    }
    io.print_i32(steps)
    io.println(" steps")
    return 0
}
```

```text output
Buzz
(lucky)
Buzz
(lucky)
FizzBuzz
111 steps
```

Conditions need no parentheses but must be `bool`, so write `if n != 0`, not `if n`.
Braces are required, and `else` goes on the line of the `}` before it. `break` and
`continue` work as you expect.

## 4. Structs

```anvil
module structs

use std.io

Point :: struct {
    x: i32
    y: i32
}

moved :: fn(p: Point, dx: i32) -> Point {
    p.x += dx  # changes this function's own copy
    return p
}

main :: fn() -> i32 {
    start := Point{ x: 1, y: 2 }
    finish := moved(start, 10)
    io.print_i32(start.x)
    io.print(" ")
    io.print_i32(finish.x)
    io.newline()
    return 0
}
```

```text output
1 11
```

Structs are values: assigning or passing one copies it. A field you leave out of
`Point{ ... }` is zero.

## 5. Choices

A `choice` is one of several cases, and each case can carry values. `match` takes it
apart.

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
        Circle(r) -> { result = 3 * r * r }
        Rect(w, h) -> { result = w * h }
        Empty -> { result = 0 }
    }
    return result
}

main :: fn() -> i32 {
    io.print_i32(area(Shape.Rect(3, 4)))
    io.newline()
    io.print_i32(area(Shape.Circle(2)))
    io.newline()
    return 0
}
```

```text output
12
12
```

Add a case and the compiler lists every `match` that forgot it. Choices are also how
functions report errors: `io.read_file` returns either `Ok(data)` or `Err(code)`.

**Try it**: delete the `Empty` arm.

## 6. Arrays, slices and strings

```anvil
module sequences

use std.io

sum :: fn(values: []i32) -> i32 {
    total := 0
    for i in cast(usize, 0)..values.len {
        total += values[i]
    }
    return total
}

main :: fn() -> i32 {
    scores: [4]i32
    for i in 0..4 {
        scores[i] = i * i
    }
    last_two: []i32
    last_two.ptr = &scores[2]
    last_two.len = 2
    io.print_i32(sum(last_two))
    io.newline()

    word := "anvil"
    io.println_i64(cast(i64, word.len))
    word.len = 3
    io.println(word)
    return 0
}
```

```text output
13
5
anv
```

`[4]i32` is an array of four; its size is part of its type. `[]i32` is a slice: a
pointer and a length, looking into someone else's storage. You make one by setting its
`ptr` and `len`. A string, `str`, is a slice of bytes.

The `cast(usize, 0)` is a rough edge: both ends of a range must have the same type, and
lengths are `usize`.

**Try it**: change `0..4` to `0..5` and run it. You get
`panic: index 4 is out of bounds; the length is 4`, with the line. Release builds leave
the check out.

## 7. Pointers

```anvil
module pointers

use std.io

Counter :: struct {
    hits: i32
}

hit :: fn(c: ^Counter) {
    c^.hits += 1
}

main :: fn() -> i32 {
    counter: Counter
    hit(&counter)
    hit(&counter)
    io.print_i32(counter.hits)
    io.newline()

    n := 5
    p := &n
    p^ = 6
    io.print_i32(n)
    io.newline()
    return 0
}
```

```text output
2
6
```

`^Counter` is a pointer to a `Counter`, `&` takes an address, and `^` after a pointer
follows it. Reading left to right, `list^.next^.value` is the value of the next one.

There is no `null` keyword. A pointer that is declared without a value is null, and
`cast(usize, p) == 0` tests for it.

## 8. Memory

Local variables live as long as their function. For anything longer you ask for memory
and give it back yourself, as in C.

```anvil
module memory

use std.io
use std.mem

Node :: struct {
    value: i32
    next: ^Node
}

push :: fn(head: ^Node, value: i32) -> ^Node {
    node := cast(^Node, mem.alloc(sizeof(Node)))
    node^ = Node{ value: value, next: head }
    return node
}

main :: fn() -> i32 {
    list: ^Node
    for i in 1..4 {
        list = push(list, i * 10)
    }
    while cast(usize, list) != 0 {
        io.print_i32(list^.value)
        io.newline()
        next := list^.next
        mem.free(cast(^u8, list))
        list = next
    }
    return 0
}
```

```text output
30
20
10
```

## 9. Modules

A module is a file, and its name is its path: `use shapes.square` reads
`shapes/square.anv`. You refer to it by the last part.

```anvil file=shapes/square.anv
module shapes.square

pub Square :: struct {
    side: i32
}

pub make :: fn(side: i32) -> Square {
    return Square{ side: side }
}

# The area of `s`.
pub area :: fn(s: Square) -> i32 {
    return s.side * s.side
}
```

```anvil file=drawing.anv
module drawing

use std.io
use shapes.square

main :: fn() -> i32 {
    s := square.make(7)
    io.print_i32(square.area(s))
    io.newline()
    return 0
}
```

```text output
49
```

`pub` lets other modules use a name. Without it a name is private to its file.

There are no headers and no forward declarations, and the order of declarations does
not matter. `make` is there because `square.Square{ side: 7 }` cannot be written from
another module; giving a type a function that makes it is the usual way.

Comments directly above a declaration are its documentation. Editors show them, and
`anvil doc` turns them into a page together with the standard library's.

## 10. Calling C

Declare a C function and call it. There is nothing to generate or wrap.

```anvil
module calling_c

use std.io

strlen :: extern fn(s: ^u8) -> usize
abs :: extern fn(n: i32) -> i32

main :: fn() -> i32 {
    io.println_i64(cast(i64, strlen("anvil")))
    io.print_i32(abs(-7))
    io.newline()
    return 0
}
```

```text output
5
7
```

A string literal becomes a zero-terminated C string where a `^u8` is needed. For a
`str` you have in a variable, `std.str` has `to_cstr`. Structs cross the border as
pointers, and functions with `...`, such as `printf`, cannot be called.

## 11. A real program

This one counts words. It uses most of what you have seen, over three files. Start a
project:

```console
$ anvil new tally
$ cd tally
```

`src/words.anv` finds the words in a text:

```anvil file=src/words.anv
module words

# Walks through a text word by word.
pub Reader :: struct {
    text: str
    at: usize
}

pub Next :: choice {
    Word(text: str)
    End
}

pub reader :: fn(text: str) -> Reader {
    return Reader{ text: text, at: 0 }
}

# The next word, or `End`. A word is a run of letters.
pub next :: fn(r: ^Reader) -> Next {
    while r^.at < r^.text.len && !is_letter(r^.text[r^.at]) {
        r^.at += 1
    }
    start := r^.at
    while r^.at < r^.text.len && is_letter(r^.text[r^.at]) {
        r^.at += 1
    }
    if start == r^.at {
        return Next.End
    }
    word := r^.text
    word.ptr = word.ptr + start
    word.len = r^.at - start
    return Next.Word(word)
}

is_letter :: fn(c: u8) -> bool {
    return c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z'
}
```

`src/counts.anv` remembers how often each one came up, in a linked list:

```anvil file=src/counts.anv
module counts

use std.mem
use std.str

Entry :: struct {
    word: []u8
    count: i32
    next: ^Entry
}

pub Counts :: struct {
    first: ^Entry
}

# Counts one more `word`. The text behind it must outlive `c`.
pub add :: fn(c: ^Counts, word: []u8) {
    e := c^.first
    while cast(usize, e) != 0 {
        if str.eq(e^.word, word) {
            e^.count += 1
            return
        }
        e = e^.next
    }
    entry := cast(^Entry, mem.alloc(sizeof(Entry)))
    entry^ = Entry{ word: word, count: 1, next: c^.first }
    c^.first = entry
}

pub release :: fn(c: ^Counts) {
    while cast(usize, c^.first) != 0 {
        rest := c^.first^.next
        mem.free(cast(^u8, c^.first))
        c^.first = rest
    }
}
```

The words have the type `[]u8` here, which is what `str` is short for: in a file that
imports `std.str`, the name `str` means the module.

`src/main.anv` puts them together:

```anvil file=src/main.anv
module main

use std.io
use counts
use words

main :: fn() -> i32 {
    reader := words.reader("the anvil and the hammer and the fire")
    tally: counts.Counts
    reading := true
    while reading {
        match words.next(&reader) {
            Word(text) -> { counts.add(&tally, text) }
            End -> { reading = false }
        }
    }

    e := tally.first
    while cast(usize, e) != 0 {
        io.print_i32(e^.count)
        io.print(" ")
        io.println(e^.word)
        e = e^.next
    }
    counts.release(&tally)
    return 0
}
```

```text output
1 fire
1 hammer
2 and
1 anvil
3 the
```

Run it with `anvil run`. Then try to make it better:

- Read the text from a file with `io.read_file`. Its reference page is one
  `anvil doc` away.
- Add `tests/words_test.anv` that checks what `words.next` does with an empty text, and
  run `anvil test`.
- Print the most frequent word first.

## Where to go next

- [Using Anvil](GUIDE.md) covers everything here in more depth, with the
  [rough edges](GUIDE.md#12-rough-edges-and-gotchas) listed honestly.
- `anvil doc` writes the reference for your project and the standard library.
- `anvil explain E0300` explains an error code.
- The [language reference](../LANGUAGE_REFERENCE.md) has the exact rules.
