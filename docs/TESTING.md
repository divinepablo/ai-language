# Testing

A test is a function whose name starts with `test_`, with no parameters and no result. There
is nothing to register and nothing to configure.

```anvil
module clamp

use std.testing

clamp :: fn(x: i64, low: i64, high: i64) -> i64 {
    if x < low {
        return low
    }
    if x > high {
        return high
    }
    return x
}

test_inside :: fn() {
    testing.expect_eq(clamp(5, 0, 10), 5, "5 is inside")
}

test_outside :: fn() {
    testing.expect_eq(clamp(-3, 0, 10), 0, "below")
    testing.expect_eq(clamp(42, 0, 10), 10, "above")
}
```

```console
$ anvil test clamp.anv
ok    clamp.test_inside
ok    clamp.test_outside

2 passed, 0 failed in 0.2 s
```

## Checks

| Call | Fails when |
| --- | --- |
| `testing.expect(ok, what)` | `ok` is false |
| `testing.expect_eq(got, want, what)` | the two `i64` numbers differ |
| `testing.expect_str(got, want, what)` | the two strings differ |

`what` is printed when the check fails, so say what should have been true. A failed check
does not stop the test, so you see every one that fails. For other integer types, `cast` to
`i64`.

## Where tests go

- **Next to the code**, as above. They can use everything in the module, private names too. `anvil run` and
  `anvil build` compile them along with the rest.
- **In `tests/`**, in a module of its own that imports the one it tests. The file must be
  named after its module: `tests/clamp_test.anv` declares `module clamp_test`. It sees what
  any other module sees, which is what the tested one marks with `pub`.

The tests themselves need no `pub`.

In a project, `anvil test` finds both. Outside of one, name the file.

## Running some of them

`--filter` takes a piece of a test's full name, which is the file and the function:

```console
$ anvil test --filter clamp.test_in
```

`anvil watch test` runs the tests again on every save.

## When a test crashes

Each test runs in a process of its own. One that crashes fails with its panic message and
trace, and the others still run. Tests are always debug builds, so an index out of bounds
fails the test that causes it.

## On a server

`anvil test` exits with 0 when everything passed and 1 when something did not. So does
`anvil fmt --check`, which makes these two lines a complete check for a build server:

```console
$ anvil fmt --check
$ anvil test
```
