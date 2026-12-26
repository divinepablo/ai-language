# Calling C

Anvil functions and C functions call each other directly. There are no bindings to generate
and no wrappers at run time. This page has the exact rules.

## Declaring a C function

`extern` gives a C function a type. The name is the one the linker sees.

```anvil
module sorting

qsort :: extern fn(base: ^u8, count: usize, size: usize, compare: fn(^u8, ^u8) -> i32)
puts :: extern fn(s: ^u8) -> i32

ascending :: fn(a: ^u8, b: ^u8) -> i32 {
    return cast(^i32, a)^ - cast(^i32, b)^
}

main :: fn() -> i32 {
    v: [3]i32
    v[0] = 3
    v[1] = 1
    v[2] = 2
    qsort(cast(^u8, &v[0]), 3, sizeof(i32), ascending)
    puts("sorted")
    return v[0] - 1
}
```

Nothing checks a declaration against the C header. If they disagree, the behaviour is
undefined, as it is in C with a wrong prototype.

## Types on both sides

| C | Anvil |
| --- | --- |
| `int8_t` … `int64_t` | `i8` … `i64` |
| `uint8_t` … `uint64_t` | `u8` … `u64` |
| `int` | `i32` |
| `long` | `i64` on Linux and macOS, `i32` on Windows |
| `size_t`, `ptrdiff_t` | `usize`, `isize` |
| `float`, `double` | `f32`, `f64` |
| `bool` | `bool` |
| `T *` | `^T` |
| `void *`, `char *`, `FILE *` | `^u8`, with a `cast` |
| `int (*)(int)` | `fn(i32) -> i32` |
| `struct` | a `struct` with the same fields in the same order, behind a pointer |
| `enum` | `i32` |

A `choice` has no counterpart in C, and neither has a slice. Pass `s.ptr` and `s.len`.

## Structs go by pointer

An Anvil struct has the layout that C gives it, so both sides can use the same memory. But an
`extern` function cannot take or return one by value ([E0309](../DIAGNOSTICS.md)). If a C
library wants that, write a small C function that takes a pointer, and link it in.

## Strings

C strings end in a zero byte, and a `str` does not.

- A literal becomes a C string where a `^u8` is expected: `puts("sorted")`.
- For any other `str`, `str.to_cstr(s)` makes a copy with the zero. You free it.
- `str.from_cstr(p)` turns a C string into a `str`, without a copy.

## Functions that cannot be called

Functions with `...`, such as `printf`, cannot be declared. Macros and `static inline`
functions are not in the library, so there is nothing to link to. In both cases, a C
function of your own can do the call.

## Linking a library

`-Xlink` passes an argument to the linker. For the math library on Linux:

```console
$ anvilc waves.anv -o waves -Xlink -lm
```

An object file works the same way:

```console
$ cc -c shim.c
$ anvilc waves.anv -o waves -Xlink shim.o
```

`anvil build` has no setting for this yet, so programs that need a library beyond C's own
are built with `anvilc`.

## Calling Anvil from C

Every function that is not `extern` can be called from C. Its symbol is the module's name, a
dot, and its own name. C identifiers have no dots, so name the symbol yourself:

```anvil
module mathlib

add :: fn(a: i32, b: i32) -> i32 {
    return a + b
}
```

```c
#include <stdio.h>

extern int add(int a, int b) __asm__("mathlib.add");

int main(void) {
    printf("%d\n", add(2, 3));
}
```

```console
$ anvilc --emit=obj mathlib.anv -o mathlib.o
$ clang main.c mathlib.o -o main
```

On macOS the C compiler puts nothing in front of an `__asm__` name but Anvil's symbols start
with `_`, so write `"_mathlib.add"` there. Functions that take or return structs, choices,
arrays or slices by value use a convention of Anvil's own, so do not call those from C.

## Calling conventions and targets

Functions use the C calling convention of the target. The target is a triple such as
`x86_64-unknown-linux-gnu`; it also sets the size of pointers and of `usize`, and how structs
are laid out. [Compiling for other systems](CROSS_COMPILING.md) has the details.
