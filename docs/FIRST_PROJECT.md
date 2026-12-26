# Your first project

In the [tour](TOUR.md) every program was handed to you. Here you build one from an empty
directory: `budget`, which reads a file of expenses and adds them up. It has three modules,
tests, and errors for bad input. It takes about half an hour, and every program below is
compiled and run by the test suite.

You need the `anvil` command on your `PATH` ([how to install it](../README.md#installing)).

## Start

```console
$ anvil new budget
$ cd budget
$ anvil run
Hello from Anvil!
```

`anvil new` made this:

| File | |
| --- | --- |
| `anvil.toml` | marks the directory as a project and names its main file |
| `src/main.anv` | the program |
| `src/greeting.anv` | a module that it uses |
| `tests/greeting_test.anv` | a test for that module |

You will not need `src/greeting.anv` and `tests/greeting_test.anv`, so delete them. Then
write some expenses to `budget.txt`, next to `anvil.toml`. The empty line is there on purpose:

```text file=budget.txt project=budget
rent 900
food 120
books 30

food 45
```

## Understand one line

The first module takes one line apart. A line can be an entry, blank, or wrong, and a
`choice` says exactly that. This is `src/entry.anv`:

```anvil file=src/entry.anv project=budget
module entry

# One line of a budget file, such as `food 120`.

pub Line :: choice {
    Entry(name: str, amount: i64)
    Blank
    Bad
}

# Takes a line apart: a name, one space, and a whole number.
pub parse :: fn(line: str) -> Line {
    if line.len == 0 {
        return Line.Blank
    }
    space := cast(usize, 0)
    while space < line.len && line[space] != ' ' {
        space += 1
    }
    if space == 0 || space + 1 >= line.len {
        return Line.Bad
    }

    amount: i64
    for i in space + 1..line.len {
        c := line[i]
        if c < '0' || c > '9' {
            return Line.Bad
        }
        amount = amount * 10 + cast(i64, c - '0')
    }
    name := line
    name.len = space
    return Line.Entry(name, amount)
}
```

Four things to notice:

- `pub` lets other modules use a name. Without it, a name is private to its file.
- `amount: i64` has no value, so it starts as zero.
- Characters are numbers of type `u8`, which is why `c - '0'` works. The `cast` makes the
  result fit `amount`.
- `name` does not copy any text. It is a pointer and a length, and setting `len` makes it
  end sooner. It stays valid as long as the line does.

## Test it

You do not need a finished program to try this. Put a test in `tests/entry_test.anv`:

```anvil file=tests/entry_test.anv project=budget
module entry_test

use std.testing
use entry

test_name_and_amount :: fn() {
    match entry.parse("food 120") {
        Entry(name, amount) -> {
            testing.expect_str(name, "food", "the name")
            testing.expect_eq(amount, 120, "the amount")
        }
        _ -> { testing.expect(false, "'food 120' is an entry") }
    }
}

test_bad_lines :: fn() {
    testing.expect(is_bad("food"), "no amount")
    testing.expect(is_bad("food "), "nothing after the space")
    testing.expect(is_bad("food 12x"), "not a number")
    testing.expect(!is_bad(""), "an empty line is fine")
}

is_bad :: fn(line: str) -> bool {
    match entry.parse(line) {
        Bad -> { return true }
        _ -> { return false }
    }
}
```

```console
$ anvil test
ok    entry_test.test_name_and_amount
ok    entry_test.test_bad_lines

2 passed, 0 failed in 0.2 s
```

Every function whose name starts with `test_` is a test. `is_bad` does not, so it is only a
helper.

**Try it**: change `120` in the first test to `121` and run it again. The report shows both
numbers.

## Add things up

The same name can come up many times, so the program needs a list that grows. Anvil has no
built-in one. This is `src/totals.anv`:

```anvil file=src/totals.anv project=budget
module totals

use std.mem
use std.str

pub Total :: struct {
    name: []u8
    amount: i64
}

# A growing array of totals, one for each name.
pub Totals :: struct {
    items: ^Total
    len: usize
    cap: usize
}

# Adds `amount` to the total for `name`. The text behind `name` must outlive `t`.
pub add :: fn(t: ^Totals, name: []u8, amount: i64) {
    for i in cast(usize, 0)..t^.len {
        if str.eq(t^.items[i].name, name) {
            t^.items[i].amount += amount
            return
        }
    }
    if t^.len == t^.cap {
        grow(t)
    }
    t^.items[t^.len] = Total{ name: name, amount: amount }
    t^.len += 1
}

pub release :: fn(t: ^Totals) {
    mem.free(cast(^u8, t^.items))
}

grow :: fn(t: ^Totals) {
    cap := t^.cap * 2 + 4
    bigger := cast(^Total, mem.alloc(cap * sizeof(Total)))
    if t^.len > 0 {
        mem.copy(cast(^u8, bigger), cast(^u8, t^.items), t^.len * sizeof(Total))
    }
    mem.free(cast(^u8, t^.items))
    t^.items = bigger
    t^.cap = cap
}
```

This is the pattern for memory in Anvil. One struct owns the memory, one function makes room,
and one function gives everything back. There is no `new_totals`, because a `Totals` that
starts as all zeros is already an empty list. `grow` has no `pub`, because only `add` needs it.

`std.str` is imported here for `str.eq`. That makes `str` the name of the module, so the type
is written `[]u8`, which means the same.

## Put it together

Replace `src/main.anv`:

```anvil file=src/main.anv project=budget
module main

use std.io
use std.mem
use entry
use totals

main :: fn(argc: i32, argv: ^^u8) -> i32 {
    if argc != 2 {
        io.println("usage: budget <file>")
        return 2
    }
    match io.read_file(argv[1]) {
        Ok(text) -> {
            code := report(text)
            mem.free(text.ptr)
            return code
        }
        Err(code) -> {
            io.println("cannot read the file")
            return 1
        }
    }
}

# Prints the total of every name in `text`, or the first line that makes no sense.
report :: fn(text: str) -> i32 {
    found: totals.Totals
    number := 1
    start := cast(usize, 0)
    for i in cast(usize, 0)..text.len + 1 {
        if i < text.len && text[i] != '\n' {
            continue
        }
        line := text
        line.ptr = text.ptr + start
        line.len = i - start
        match entry.parse(line) {
            Entry(name, amount) -> { totals.add(&found, name, amount) }
            Blank -> {}
            Bad -> {
                io.print("cannot understand line ")
                io.print_i32(number)
                io.newline()
                totals.release(&found)
                return 1
            }
        }
        start = i + 1
        number += 1
    }

    sum: i64
    for i in cast(usize, 0)..found.len {
        total := found.items[i]
        print_row(total.name, total.amount)
        sum += total.amount
    }
    print_row("total", sum)
    totals.release(&found)
    return 0
}

print_row :: fn(name: str, amount: i64) {
    io.print(name)
    for i in name.len..10 {
        io.print(" ")
    }
    io.println_i64(amount)
}
```

Arguments for your program go after `--`:

```console
$ anvil run -- budget.txt
```

```text output args=budget.txt
rent      900
food      165
books     30
total     1095
```

`main` can take the arguments as C does: a count, and a pointer to that many C strings. The
first one is the program's own name. What `main` returns is the exit code.

`io.read_file` returns a `choice` as well, so there is no way to use the text without
deciding what happens when there is none. `Ok` hands over memory that you free, and `report`
is done with it by then.

## When it goes wrong

Try what users will do. A file that does not exist:

```console
$ anvil run -- nothing.txt
cannot read the file
```

Add a line `coffee` without an amount to `budget.txt`:

```console
$ anvil run -- budget.txt
cannot understand line 6
```

Take that line out again. Now make a mistake of your own. In `report`, change
`i < text.len && text[i]` to `i <= text.len && text[i]`, which reads one byte too far:

```console
$ anvil run -- budget.txt
panic: index 36 is out of bounds; the length is 36
  at main.report (/home/you/budget/src/main.anv:32:29)
  at main (/home/you/budget/src/main.anv:15:21)
```

In C this would often seem to work. `anvil run` makes debug builds, which check every index
and stop at the first bad one, with the way the program got there. Change it back.

## Finish

```console
$ anvil fmt
$ anvil test
$ anvil build --release
Built build/budget
```

`anvil fmt` puts your files in the standard layout. `build/budget` is an ordinary program
that needs nothing from Anvil to run. A release build is optimized and leaves the checks out.

## Where to go next

Some ways to make it better, from easy to hard:

- Line up the amounts on the right, by counting digits first.
- Accept several spaces between the name and the amount. Write the test before the code.
- Accept amounts such as `12.50`. Keep them as whole cents.
- Sort by amount. A comparison can be passed as a
  [function pointer](GUIDE.md#7-functions-and-function-pointers).

Then read [the guide](GUIDE.md) for the parts this skipped, and [Calling C](C_INTEROP.md)
to use libraries that already exist.
