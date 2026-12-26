# Bootstrap verification

The compiler built by itself:

- `bootstrap_test.py`: builds Stage 1 with Stage 0, Stage 2 with Stage 1 and Stage 3
  with Stage 2, and requires them to be the same compiler, at `-O0`, at `-O2`, with
  `--checks` and with `-g`. Run it by hand with no
  arguments after a build. In `ctest` it is `bootstrap.stages`, and it provides the
  Stage 2 binary that the `stage2.*` tests use.

Stage 0 (C++) against Stage 1 (`self-host/`):

- `stage1_diff_test.py`: identical tokens, ASTs, types and MIR; `corpus/` holds
  inputs the real sources do not reach.
- `diagnostics_test.py`: identical errors for invalid programs, from
  `diagnostics_cases.txt` and from random mutations.
- `stage1_driver_test.py`: the Stage 1 driver, and proof that it is Stage 1. The
  last two also run on Stage 2.
- `flags_test.py`: the same checks and debug info with `-g` and `--checks`.
- `mir_roundtrip_test.py`: MIR text is a faithful serialization, positions included.
