# Anvil — Architecture

Living document: how the system fits together and what state it is actually in.
Companion documents: [DECISIONS.md](DECISIONS.md) (why), [LANGUAGE_REFERENCE.md](LANGUAGE_REFERENCE.md)
(what the language is), [docs/PROJECT_BRIEF.md](docs/PROJECT_BRIEF.md) (the standing charter).

## Current state

**Phase 3 complete (2026-07-20).** Full static semantics: scoped symbol tables, name
resolution, exact-match type checking with literal adaptation and `cast(T, x)`
conversions (D-0012), struct/choice member resolution with by-value cycle detection,
lvalue and return-path analysis, match checking, and constant folding for array
sizes/constants/globals. The typed AST is `SemaResult`'s side tables over the parse
AST. 118 test cases / 692 assertions green. Sema is single-file for now; `use` is
parsed but module semantics land in Phase 5. Next: **Phase 4 — MIR + LLVM backend**.

| Stage                  | Component                                   | State           |
| ---------------------- | ------------------------------------------- | --------------- |
| Source & diagnostics   | `SourceManager`, `Span`, diagnostics engine | **done** (Phase 1) |
| Lexer                  | `Lexer`, `Token`, terminator insertion      | **done** (Phase 1) |
| Parser / AST           | `Parser`, `ast::` nodes + S-expr printer    | **done** (Phase 2) |
| Sema                   | `sema::Sema` → `SemaResult` typed-AST tables | **done** (Phase 3, single-file) |
| MIR                    | `anvil::mir`                                | not started (Phase 4) |
| Backend interface      | `anvil::backend::CodegenBackend`            | not started (Phase 4) |
| LLVM backend           | `anvil::backend` (llvm)                     | smoke stub only (proves LLVM links) |
| Linker integration     | `anvil::platform`                           | not started (Phase 4) |
| Driver / CLI           | `anvilc`                                    | banner stub only |

## Pipeline

```
source (.anv files)
        │
        ▼
   [ Lexer ]               ──▶ token stream
        ▼
   [ Parser ]              ──▶ AST
        ▼
   [ Sema ]                ──▶ typed AST  (name resolution, type checking)
        ▼
   [ MIR lowering ]        ──▶ MIR — target-independent mid-level IR
        │
        │   ═══ portability boundary ═══
        ▼
   [ CodegenBackend ]      ──▶ abstract interface (consumes MIR only)
        ▼
   [ LLVMBackend ]         ──▶ LLVM IR ─▶ passes ─▶ TargetMachine ─▶ object file
        ▼
   [ Linker ]              ──▶ executable / library
```

### Enforced invariants

1. **Dependency direction.** diagnostics ← lexer ← parser/AST ← sema ← MIR ←
   backend-interface ← LLVM backend ← driver. Front-end code never includes anything
   from a backend. Concretely: **no LLVM header may be included outside
   `compiler/*/backend/llvm/`** (D-0002). The driver may depend on the backend
   *interface* and on backend factory functions, never on LLVM types.
2. **Spans from day one.** Every token, AST node, and diagnostic carries a
   `SourceLocation`/`Span`; error reporting is never bolted on later.
3. **OS isolation.** OS-specific behavior (subprocess invocation for the linker, path
   handling beyond `std::filesystem`) lives in `compiler/*/platform/`. Frontend and MIR
   code never branch on OS.
4. **Two portabilities.** Cross-compilation (host X targets Y) flows from LLVM target
   triples through `TargetOptions`; host portability (building anvilc itself elsewhere)
   flows from invariant 3. The `platform/` layer plus CMake are the only places that
   know the build is currently Windows-hosted.

## Toolchain pin (host build)

| Item            | Pin                                                                 |
| --------------- | ------------------------------------------------------------------- |
| LLVM            | **22.1.5**, official `clang+llvm-22.1.5-x86_64-pc-windows-msvc` dev archive, at `C:\Users\divine\toolchains\clang+llvm-22.1.5-x86_64-pc-windows-msvc` |
| C++ compiler    | clang-cl 22.1.5 (`C:\Program Files\LLVM\bin`), MSVC ABI, C++20      |
| Build           | CMake ≥ 3.21 + Ninja, presets in `CMakePresets.json` (+ git-ignored `CMakeUserPresets.json` carrying the machine-local `LLVM_DIR`) |
| VS environment  | Visual Studio 2026 (18) Community; `tools/build.ps1` imports the x64 dev env via vswhere before running any build command |
| CRT / RTTI      | Static CRT `/MT` and `/GR-` project-wide to match the official LLVM release libs (see D-0003); dev config is RelWithDebInfo |
| Test framework  | Catch2 v3.8.0, vendored amalgamated at `tests/vendor/catch2/`       |

Standard dev loop (any shell):

```
powershell -NoProfile -ExecutionPolicy Bypass -File tools\build.ps1 cmake --preset local
powershell -NoProfile -ExecutionPolicy Bypass -File tools\build.ps1 cmake --build --preset local
powershell -NoProfile -ExecutionPolicy Bypass -File tools\build.ps1 ctest --preset local
```

## Build targets

| CMake target        | Kind       | Contents                                                     |
| ------------------- | ---------- | ------------------------------------------------------------ |
| `anvil_diagnostics` | static lib | `SourceManager`, `Span`, `DiagnosticEngine` + caret renderer (LLVM-free) |
| `anvil_lexer`       | static lib | `Token`/`TokenKind`, pull `Lexer` with terminator insertion (LLVM-free) |
| `anvil_ast`         | static lib | `ast::` node set (variant-based) + S-expression printer (LLVM-free) |
| `anvil_parser`      | static lib | recursive-descent + Pratt `Parser` with error recovery (LLVM-free) |
| `anvil_sema`        | static lib | interned `Type`s, symbol tables, checker producing `SemaResult` (LLVM-free) |
| `anvil_backend_llvm`| static lib | the only code allowed to include LLVM headers; links LLVM component libs |
| `anvilc`            | executable | driver; Phase 0: banner stub calling the backend's version query |
| `catch2`            | static lib | vendored Catch2 amalgamated                                  |
| `anvil_unit_tests`  | executable | Catch2 unit tests (`tests/unit/*.cpp`); registered with CTest |

As stages land, each becomes its own static library (next: `anvil_mir`) so the
dependency direction in invariant 1 is enforced by the link graph, not convention.

## Repository layout

See the table in [README.md](README.md). `compiler/include/anvil/<stage>/` holds public
headers, `compiler/src/<stage>/` the implementations, mirrored one-to-one. Subdirectories
are created when their phase begins, not before.

## Self-hosting posture (why the architecture looks like this)

- MIR is the seam: a future non-LLVM backend, or the self-hosted compiler's Stage 1
  codegen, consumes MIR and never the AST.
- LLVM C++ API usage stays inside `backend/llvm/` so the self-hosted compiler can later
  drive LLVM through the stable `llvm-c` C ABI without touching anything above the
  backend boundary.
- The stdlib grows only as far as self-hosting requires (charter §6.5).
