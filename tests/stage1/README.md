# Tests of the self-hosted compiler

These check `self-host/` against expectations that are written down here, not against
`anvilc`. They would go on working without the C++ front end.

- `*_test.anv`: unit tests in Anvil. They import the compiler's modules and call them
  directly; `support.anv` has what they share. In `ctest` they are `stage1.unit.<name>`.
- `recorded_test.py`: compares everything the compiler prints for the programs in
  `tests/bootstrap/corpus/`, `tests/golden/` and `tests/bootstrap/diagnostics_cases.txt`
  with `recorded/`. In `ctest` it is `stage1.recorded` and `stage2.recorded`.

To run one file of unit tests by hand, after a build:

```
python tests/stage1/unit_test.py --anvil build/compiler/anvil --root . \
    --platform self-host/platform/posix --workdir build/unit sema_test
```

After a change that is meant to alter the compiler's output, record it again and read the
difference in Git before committing it:

```
python tests/stage1/recorded_test.py --anvilc build/compiler/anvilc1 --root . \
    --workdir build/recorded --update
```

A new error message needs a case in `tests/bootstrap/diagnostics_cases.txt`, or
`recorded_test.py` fails.
