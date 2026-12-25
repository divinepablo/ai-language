# Bootstrap verification

Stage 0 (C++) against Stage 1 (`self-host/`):

- `stage1_diff_test.py`: identical tokens, ASTs, types and MIR; `corpus/` holds
  inputs the real sources do not reach.
- `diagnostics_test.py`: identical errors for invalid programs, from
  `diagnostics_cases.txt` and from random mutations.
- `stage1_driver_test.py`: the Stage 1 driver, and proof that it is Stage 1.
- `mir_roundtrip_test.py`: MIR text is a faithful serialization.

Stage 1 → Stage 2 comparison is Phase 8.
