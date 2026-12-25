# Coming from C

What you know from C, and how to write it in Anvil. The machine underneath is the same:
manual memory, pointers, structs with C's layout, undefined behaviour when you break the
rules. The examples at the end are compiled and run by the test suite. For a guided
start, take the [tour](TOUR.md).

## Declarations

| C                                   | Anvil                                             |
| ----------------------------------- | ------------------------------------------------- |
| `int count = 3;`                    | `count := 3` or `count: i32 = 3`                  |
| `int count;` (garbage)              | `count: i32` (always zero)                        |
| `#define LIMIT 100`, `const`        | `LIMIT :: 100`, at the top level only             |
| `enum { RED, GREEN };`              | `Color :: choice { Red, Green }`                  |
| `int add(int a, int b) { … }`       | `add :: fn(a: i32, b: i32) -> i32 { … }`          |
| `void f(void)`                      | `f :: fn()`                                       |
| `typedef struct { int x; } Point;`  | `Point :: struct { x: i32 }`                      |
| `struct` with a tag and a `union`   | `Shape :: choice { Circle(r: i32), Empty }`       |
| `int (*op)(int, int)`               | `op: fn(i32, i32) -> i32`                         |
| `static`                            | nothing; every name belongs to its module         |

## Types

| C                                   | Anvil                                             |
| ----------------------------------- | ------------------------------------------------- |
| `char`, `short`, `int`, `long long` | `i8`, `i16`, `i32`, `i64`                         |
| `unsigned char` … `uint64_t`        | `u8` … `u64`                                      |
| `size_t`, `ptrdiff_t`               | `usize`, `isize`                                  |
| `float`, `double`                   | `f32`, `f64`                                      |
| `char *` as text                    | `str`, a pointer and a length                     |
| `char *` for a C function           | `^u8`                                             |
| `int a[8]`                          | `a: [8]i32`                                       |
| `(long)x`                           | `cast(i64, x)`                                    |
| `x + y` with an `int` and a `long`  | an error until you `cast` one                     |

## Pointers and memory

| C                                   | Anvil                                             |
| ----------------------------------- | ------------------------------------------------- |
| `int *p = &x;`                      | `p := &x`, of type `^i32`                         |
| `*p = 5;`                           | `p^ = 5`                                          |
| `p->next->value`                    | `p^.next^.value`                                  |
| `p + 1`, `p[1]`                     | the same                                          |
| `NULL`                              | `p: ^T` without a value, or `cast(^T, cast(usize, 0))` |
| `if (p)`, `if (!p)`                 | `if cast(usize, p) != 0`, `== 0`                  |
| `T *p = malloc(sizeof *p);`         | `p := cast(^T, mem.alloc(sizeof(T)))`             |
| `calloc(1, n)`                      | `mem.alloc_zeroed(n)`                             |
| `free(p);`                          | `mem.free(cast(^u8, p))`                          |
| `memcpy(d, s, n)`                   | `mem.copy(d, s, n)`                               |

**Arrays do not decay.** An array is a value: assigning one, or passing it to a
function, copies all of it. To pass it by reference, pass `&a`, `&a[0]`, or a slice
`[]T`, which carries the length along.

## Statements

| C                                   | Anvil                                             |
| ----------------------------------- | ------------------------------------------------- |
| `;`                                 | the end of the line                               |
| `if (n) { … }`                      | `if n != 0 { … }`; the condition must be `bool`   |
| `if (n) return;`                    | braces are always needed                          |
| `for (int i = 0; i < n; i++)`       | `for i in 0..n`                                   |
| `for (;;)`                          | `while true`                                      |
| `do { … } while (c);`               | `while true { …`, then `if !c { break }` `}`      |
| `i++`                               | `i += 1`                                          |
| `c ? a : b`                         | `if` and `else`                                   |
| `switch`, `case`, `break`           | `match`; no fall-through, every case covered      |
| `goto`                              | nothing                                           |

## Files, libraries and tools

| C                                   | Anvil                                             |
| ----------------------------------- | ------------------------------------------------- |
| `#include <stdio.h>`                | `use std.io`, then `io.print`                     |
| `#include "shapes.h"`               | `use shapes`, which reads `shapes.anv`            |
| header files, prototypes            | nothing; order does not matter                    |
| `extern int abs(int);`              | `abs :: extern fn(n: i32) -> i32`                 |
| `printf("%d\n", n)`                 | `io.print_i32(n)` and `io.newline()`              |
| `strlen(s)`                         | `s.len`                                           |
| `strcmp(a, b) == 0`                 | `str.eq(a, b)` from `std.str`                     |
| `errno`, `-1`                       | a `choice` such as `Ok(data)` or `Err(code)`      |
| `assert(x)`                         | `panic.assert(x, "why")` from `std.panic`         |
| `/* … */`, `//`                     | `#` to the end of the line                        |
| `make`, `cmake`                     | `anvil build`                                     |
| `cc -g -fsanitize=address`          | what `anvil run` does by default, for bounds, null and division |
| `gdb`, `lldb`                       | the same                                          |

## Surprises

- `printf` and other functions with `...` cannot be called.
- `^` is only for pointers. Exclusive or is `a ~ b`, and `~a` is still the complement.
- `str` has no zero at its end. Use `str.to_cstr` before giving one to C.
- In a file with `use std.str`, `str` means that module. Write the type as `[]u8`.
- `for i in 0..s.len` is an error, because `0` is an `i32`. Write
  `for i in cast(usize, 0)..s.len`.
- `K :: 5` works at the top level only. Inside a function, use `:=`.
- Structs cannot be passed to or returned from C by value. Pass a pointer.

## Side by side

In C:

```c
#include <stdio.h>
#include <stdlib.h>

struct Stack { int *items; size_t len, cap; };

void push(struct Stack *s, int item) {
    if (s->len == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 4;
        s->items = realloc(s->items, s->cap * sizeof *s->items);
    }
    s->items[s->len++] = item;
}

int main(void) {
    struct Stack s = {0};
    for (int i = 0; i < 10; i++) push(&s, i * i);
    while (s.len > 7) printf("%d\n", s.items[--s.len]);
    free(s.items);
}
```

In Anvil:

```anvil
module stack

use std.io
use std.mem

realloc :: extern fn(p: ^u8, size: usize) -> ^u8

Stack :: struct {
    items: ^i32
    len: usize
    cap: usize
}

push :: fn(s: ^Stack, item: i32) {
    if s^.len == s^.cap {
        if s^.cap == 0 {
            s^.cap = 4
        } else {
            s^.cap = s^.cap * 2
        }
        s^.items = cast(^i32, realloc(cast(^u8, s^.items), s^.cap * sizeof(i32)))
    }
    s^.items[s^.len] = item
    s^.len += 1
}

main :: fn() -> i32 {
    s: Stack
    for i in 0..10 {
        push(&s, i * i)
    }
    while s.len > 7 {
        s.len -= 1
        io.print_i32(s.items[s.len])
        io.newline()
    }
    mem.free(cast(^u8, s.items))
    return 0
}
```

```text output
81
64
49
```

The rows of the tables, as one program:

```anvil
module rows

use std.io
use std.mem
use std.panic
use std.str

LIMIT :: 100

Color :: choice { Red, Green }

Point :: struct {
    x: i32
    next: ^Point
}

double :: fn(n: i32) -> i32 {
    return n * 2
}

change :: fn(copy: [2]i32, original: ^[2]i32) {
    copy[0] = 7
    original^[1] = 7
}

main :: fn() -> i32 {
    x: i32
    p := &x
    p^ = 5
    op: fn(i32) -> i32 = double
    panic.assert(op(x) == 10, "function pointers")

    a: [2]i32
    change(a, &a)
    panic.assert(a[0] == 0 && a[1] == 7, "arrays are values")
    first := &a[0]
    panic.assert(first[1] == 7 && (first + 1)^ == 7, "pointer arithmetic")

    node := cast(^Point, mem.alloc_zeroed(sizeof(Point)))
    node^.next = node
    node^.next^.x = LIMIT
    panic.assert(node^.x == 100, "p->next->x")
    mem.free(cast(^u8, node))

    nothing: ^Point
    same := cast(^Point, cast(usize, 0))
    panic.assert(cast(usize, nothing) == 0 && nothing == same, "null")

    match Color.Green {
        Red -> { io.println("red") }
        Green -> { io.println("green") }
    }
    panic.assert(str.eq("abc", "abc") && 6 ~ 3 == 5, "strings and exclusive or")
    return 0
}
```

```text output
green
```
