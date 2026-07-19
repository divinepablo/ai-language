# Project Brief: Anvil — A Modular, LLVM-Backed, Self-Hosting Systems Language

> This is the standing project charter, preserved verbatim from the kickoff message.
> Re-read it at the start of every session. §9 is the execution order; §2 the standing
> operating rules. Current progress is tracked in [ARCHITECTURE.md](../ARCHITECTURE.md).

**How to use this document:** This is a persistent project charter, not a one-shot
instruction. Re-read it at the start of every session. Treat §9 as your execution order
and §2 as your standing operating rules.

**Naming note:** "Anvil" / `.anv` / `anvilc` are concrete placeholder names used
throughout so this brief is unambiguous and immediately actionable. Rename freely — just
pick once, early, and be consistent everywhere (repo, file extension, binary, module
prefixes). *(Resolved: names kept — D-0001.)*

## 1. Mission

Act as a senior compiler engineer and language designer. Build **Anvil**, a new
statically-typed, compiled programming language, together with its compiler, `anvilc`.

- Capabilities close to C: manual memory management, pointers, structs, a thin runtime,
  direct C ABI interop. This is a systems language, not a scripting or managed language.
- A syntax that is genuinely its own — not a re-skinned C.
- A compiler written in modern C++, structured as a pipeline of independent, swappable
  stages, with LLVM as the primary code-generation backend.
- Designed for portability from day one: new compilation targets should be addable
  without touching the front end.
- Designed with self-hosting as an explicit long-term goal: the language and its early
  standard library must eventually be capable of expressing the compiler itself.

This is a large, multi-session undertaking. Work methodically through the phases in §9 —
do not attempt to build the whole thing in one pass.

## 2. Operating Principles

- Follow the phases in §9, in order. Don't start phase N+1 until phase N's Definition of
  Done is met.
- Keep the build green: every commit compiles, and the test suite for all completed
  phases passes.
- Write tests alongside each feature, not after. Every new language capability ships
  with at least one golden test.
- Maintain three living documents, updated as you go (not written once and abandoned):
  - `ARCHITECTURE.md` — how the system fits together, current state.
  - `DECISIONS.md` — an append-only log of design decisions and the reasoning behind them.
  - `LANGUAGE_REFERENCE.md` — the grammar and semantics of whatever subset of Anvil
    currently exists.
- When you hit a genuine design fork (a syntax detail, an IR node shape, a
  calling-convention choice), make a reasoned call, record it with rationale in
  `DECISIONS.md`, and keep moving. Most decisions are reversible — don't stall waiting
  for input on them.
- Only escalate to the user for decisions that are expensive to reverse and change
  project direction — e.g., dropping LLVM, abandoning self-hosting as a goal, or
  changing the core memory model.
- Prefer small, reviewable, incremental commits over large rewrites.
- Favor correctness and clarity over performance until Phase 6.

## 3. Hard Requirements

- Implementation language: C++ (C++20 minimum).
- The compiler pipeline is modular: lexer → parser/AST → semantic analysis → a
  target-independent mid-level IR → one or more backends. Dependencies flow one
  direction only — front-end code must never `#include` anything from a backend.
- LLVM is the primary backend. It sits behind an abstract interface so other backends
  could be added later without touching the front end.
- Cross-compilation is a first-class capability, driven by LLVM target triples.
- Self-hosting is an explicit staged goal (Stage 0 / Stage 1 / Stage 2 bootstrap — see
  §7), reached only after the language clears the capability bar in §6.4. It is not a
  v1 requirement, but the architecture must not foreclose it.
- Language capability level: comparable to C — manual memory management, pointers,
  arrays, structs, functions, no garbage collector, no exceptions, direct C ABI interop.
- Syntax: must not read as a C clone. Design a distinct, internally consistent lexical
  and grammatical identity (see §6.2).

## 4. Architecture & Compilation Pipeline

```
source (.anv files)
        │
        ▼
   [ Lexer ]              ──▶ token stream
        │
        ▼
   [ Parser ]              ──▶ AST
        │
        ▼
   [ Sema ]                ──▶ typed AST  (name resolution, type checking)
        │
        ▼
   [ MIR lowering ]        ──▶ Mid-level IR — target-independent
        │
        │   ═══ portability boundary ═══
        │   everything above this line never mentions a backend type
        │   everything below this line is backend-specific
        ▼
   [ CodegenBackend interface ]
        │
        ▼
   [ LLVMBackend ]         ──▶ LLVM IR ──▶ optimization passes ──▶ TargetMachine ──▶ object file
        │
        ▼
   [ Linker ]              ──▶ executable / library
```

Stages:

1. **Source & Diagnostics.** UTF-8 source loading behind a `SourceManager`. Every
   token, AST node, and diagnostic carries a precise `SourceLocation`/`Span` from this
   point forward — do not bolt error reporting on later.
2. **Lexer.** Hand-written, allocation-light. Stateless enough to run over independent
   files/modules (a prerequisite for later parallel compilation).
3. **Parser.** Recursive descent for statements/declarations; Pratt
   (precedence-climbing) parsing for expressions. Produces the AST. Should recover from
   a syntax error well enough to report more than just the first one per file.
4. **AST.** Target- and backend-agnostic. Consider a `std::variant`-based node
   representation with `std::visit`, as a more modern alternative to a classic OOP
   visitor hierarchy — either works, pick one and stay consistent.
5. **Semantic analysis (Sema).** Symbol tables, scoping, name resolution, full static
   type checking, trivial constant folding. Produces a typed AST.
6. **Mid-level IR (MIR).** A small, target-independent representation (a simple SSA-ish
   or three-address form is enough) that the typed AST lowers into. This is the seam
   that makes the compiler portable: a hypothetical second backend, or a future
   non-LLVM Stage-0 path, only ever needs to consume MIR — never the AST.
7. **Backend(s).** Implementations of a `CodegenBackend` interface that consume MIR.
   `LLVMBackend` is the first and, for a long while, only implementation. A sketch:

```cpp
namespace anvil::backend {

struct TargetOptions {
    std::string targetTriple;   // e.g. "x86_64-unknown-linux-gnu"
    int optLevel = 0;           // 0..3
};

class CodegenBackend {
public:
    virtual ~CodegenBackend() = default;
    virtual bool emitModule(const mir::Module& module,
                             const TargetOptions& opts,
                             const std::filesystem::path& outputObjectFile) = 0;
};

} // namespace anvil::backend
```

8. **Object emission & linking.** `TargetMachine`-driven object file emission, then a
   link step — either shelling out to the system linker, or linking against LLVM's
   `lld` libraries directly for a more self-contained toolchain.
9. **Driver/CLI (`anvilc`).** Wires the above together: `-O0..3`, `--target=<triple>`,
   `--emit=ast|mir|llvm-ir|obj`, `-o`.

**Platform abstraction.** Isolate OS-specific behavior (invoking the linker as a
subprocess, path handling) behind a small `platform/` module, so the C++ implementation
itself builds cleanly on Linux, macOS, and Windows without frontend or MIR code ever
branching on OS.

**Two meanings of "portable" — cover both:**

- *Cross-compilation:* a compiler running on host X produces code for target Y. Mostly
  comes for free once the LLVM backend correctly uses target triples + `TargetMachine`.
- *Host portability:* the C++ compiler itself builds and runs on multiple developer
  platforms. Comes from disciplined use of the `platform/` abstraction and avoiding
  OS-specific code elsewhere.

A good way to validate that the `CodegenBackend` abstraction is real (not just
theoretical) is to eventually add a second, minimal backend — for example, one that
transpiles MIR to portable C. This is optional/stretch, not required for v1, but keep
the interface honest enough that it would be possible without frontend changes.

## 5. LLVM Integration

At time of writing, LLVM 22.x is the current stable series (LLVM 21.x is the prior
stable series still in wide use). LLVM's C++ API is not stable across major versions —
pin to a specific major version early, record the exact version in `ARCHITECTURE.md`,
and re-verify API usage against that version's headers/docs rather than assuming a
remembered API surface. *(Resolved: pinned 22.1.5 — D-0002.)*

- Use LLVM's C++ API in the Stage 0 (C++) compiler: `LLVMContext`, `Module`,
  `IRBuilder`, `Function`/`BasicBlock`/`Value`/`Type` to build LLVM IR from MIR.
- Run LLVM's module verifier on every generated module before proceeding — catch
  codegen bugs at the LLVM IR level, not at the linker or, worse, at runtime.
- Use LLVM's current pass-manager infrastructure to run optimizations at the requested
  `-O` level. Check the installed LLVM version's own documentation for the current
  idiomatic pass-manager API rather than assuming a specific one — this has shifted
  across LLVM releases.
- Use `TargetMachine` plus a target triple for object emission. Default to the host
  triple; accept `--target=<triple>` for cross-compilation. This is what makes
  multi-architecture support essentially free once the backend is correct.
- For linking, start by shelling out to the system linker (`cc`/`clang`/`ld`); consider
  linking against LLVM's `lld` libraries directly later for a more self-contained,
  portable toolchain — this matters more once you're bootstrapping on less common
  platforms.

**Forward-compatibility note for self-hosting.** Stage 0 can freely use LLVM's full,
template-heavy C++ API. But once Anvil compiles itself, an Anvil-native compiler cannot
easily call C++ APIs through FFI — Anvil's FFI will most naturally bind to a stable C
ABI. LLVM ships exactly that: the `llvm-c` C API. You don't need to build against it
now, but design `CodegenBackend` so that all LLVM-C++-API usage stays contained inside
`backend/llvm/` and never leaks into MIR, sema, or the driver. That containment is what
will let a future self-hosted Anvil compiler drive LLVM through `llvm-c` without
redesigning anything above the backend boundary.

Minimal CMake shape to start from:

```cmake
find_package(LLVM REQUIRED CONFIG)
message(STATUS "Building against LLVM ${LLVM_PACKAGE_VERSION}")

include_directories(${LLVM_INCLUDE_DIRS})
add_definitions(${LLVM_DEFINITIONS})

llvm_map_components_to_libnames(llvm_libs
  core support irreader target native passes)

add_executable(anvilc ${ANVILC_SOURCES})
target_link_libraries(anvilc PRIVATE ${llvm_libs})
```

## 6. Language Design Brief

### 6.1 Semantics — close to C

- Fixed-width primitive types: `i8/i16/i32/i64`, `u8/u16/u32/u64`, `f32/f64`, `bool`,
  plus a pointer type.
- Structs. Consider tagged unions/enums as a deliberate, well-scoped improvement over
  C's weak enums.
- Arrays, pointers, explicit address-of/dereference, pointer arithmetic.
- Manual memory management — no garbage collector. Provide `alloc`/`free`-style
  primitives (fine to wrap `malloc`/`free` via FFI initially).
- Functions, recursion, function pointers.
- Standard control flow: `if`/`else`, `while`, `for`, some form of `switch`/`match`.
- No exceptions. Pick one explicit error-signaling convention deliberately (multiple
  return values, a result-style tagged union, or error codes) and document it in
  `DECISIONS.md`.
- Static typing; no runtime reflection.
- Direct C ABI interop: an `extern`/`foreign`-style declaration form for calling into
  existing C libraries (starting with libc), with codegen using the platform's standard
  C calling convention.
- A module/import system to replace C's textual `#include` — a good, well-bounded place
  to improve on C.

### 6.2 Syntax — make it your own

Do not clone C's grammar. Decide the following deliberately, early, and document each
choice in `DECISIONS.md`:

- Statement termination — semicolons, or newline-sensitive?
- Type placement — before the name (C-style) or after (`name: Type`)?
- Mutability default — mutable-by-default like C, or immutable-by-default with an
  explicit `mut`?
- Block delimiters and general punctuation identity.

Whatever you land on, the grammar must be unambiguous and fully describable in EBNF (or
similar) in `LANGUAGE_REFERENCE.md`.

### 6.3 Illustrative example — not a spec

This shows capability level and a possible syntax direction. Don't treat the
punctuation as mandated — design your own coherent grammar and apply it consistently.

```
module geometry

use std.io

struct Point {
    x: i32,
    y: i32,
}

fn distance_sq(a: Point, b: Point) -> i32 {
    let dx: i32 = a.x - b.x
    let dy: i32 = a.y - b.y
    return dx * dx + dy * dy
}

fn factorial(n: u64) -> u64 {
    if n <= 1 {
        return 1
    }
    return n * factorial(n - 1)
}

fn main() -> i32 {
    let origin = Point { x: 0, y: 0 }
    let p = Point { x: 3, y: 4 }

    io.print_i32(distance_sq(origin, p))
    io.print_u64(factorial(10))
    return 0
}
```

### 6.4 Capabilities required before attempting self-hosting

A compiler needs a certain feature floor to be writable in its own language. Do not
begin Phase 7 until all of these are implemented and covered by golden tests:

- Structs and tagged unions/enums
- Pointers plus manual allocation
- Growable arrays/buffers (even a minimal built-in one)
- A string type better than a raw null-terminated C string (length + pointer, i.e. a
  slice)
- Recursion
- File I/O
- A module system usable across many source files
- Function pointers

### 6.5 Explicit non-goals for v1

Keep these off the table for v1 — list them as possible future extensions, not
requirements, so scope stays finishable:

- Garbage collection
- Generics/templates
- Operator overloading
- Exceptions/unwinding
- Closures/lambdas with captures (plain function pointers suffice for v1)
- Async/coroutines
- A large standard library — keep it C-sized: memory, strings, basic I/O, and just
  enough to self-host. Not a batteries-included ecosystem.

## 7. Self-Hosting Roadmap

- **Stage 0** — the C++ implementation of `anvilc`. This is the only compiler that must
  exist for the project to be useful, and it remains the reference implementation until
  self-hosting is proven out.
- **Stage 1** — once the language clears the bar in §6.4, port compiler components into
  Anvil itself, in this order: lexer (most mechanical, lowest risk) → parser/AST → sema
  → MIR lowering. Compile this Anvil-language compiler source using Stage 0. The result
  is a Stage 1 `anvilc`: an Anvil compiler, written in Anvil, produced by the C++
  compiler.
- **Stage 2** — use the Stage 1 binary to compile the same Anvil compiler source again.
  Compare Stage 1's and Stage 2's output — ideally identical object code, or at minimum
  identical behavior across the full test suite. A clean Stage1/Stage2 match is the
  standard proof that self-hosting is correct and stable (the same technique GCC,
  Clang/LLVM, and Rust all use).
- Once Stage 1/2 are stable, freeze the C++ Stage 0 implementation (bugfixes only). New
  language development thereafter happens in the self-hosted compiler, always
  bootstrapped from the last known-good snapshot rather than rebuilt from scratch each
  time.
- This is a later-phase milestone (§9, Phases 7–8). Don't attempt it before Stage 0 is
  feature-complete per §6.4.

## 8. Suggested Repository Layout

```
anvil/
├── README.md
├── ARCHITECTURE.md
├── DECISIONS.md
├── LANGUAGE_REFERENCE.md
├── CMakeLists.txt
├── compiler/                  # Stage 0, written in C++
│   ├── include/anvil/
│   │   ├── diagnostics/
│   │   ├── lexer/
│   │   ├── parser/
│   │   ├── ast/
│   │   ├── sema/
│   │   ├── mir/                # target-independent IR
│   │   ├── backend/
│   │   │   ├── backend.hpp     # abstract CodegenBackend
│   │   │   └── llvm/           # LLVM implementation
│   │   ├── platform/           # OS-specific isolation layer
│   │   └── driver/
│   └── src/                    # mirrors include/
├── stdlib/                     # Anvil standard library, written in Anvil
├── self-host/                  # self-hosted compiler source (Phase 7+)
├── tests/
│   ├── unit/                   # lexer/parser/sema unit tests
│   ├── golden/                 # .anv programs + expected stdout/exit code
│   └── bootstrap/              # stage0/1/2 comparison scripts
└── tools/
```

## 9. Development Phases & Definition of Done

**Phase 0 — Scaffolding.** Repo layout per §8; CMake builds an (empty) `anvilc`; LLVM
found and linked; one trivial unit test runs. *DoD:* clean `cmake --build .` succeeds;
`ctest` runs (even with near-zero real tests yet).

**Phase 1 — Lexer.** Token types, `SourceManager`/`Span`, hand-written lexer,
diagnostics for malformed tokens. *DoD:* unit tests cover every token class, comments,
string/number literal edge cases, and at least one malformed input with a correctly
located error.

**Phase 2 — Parser & AST.** Recursive-descent + precedence-climbing expression parser,
full v1 AST node set, an AST pretty-printer, basic error recovery (more than one
diagnostic per file where reasonable). *DoD:* the parser produces correct ASTs
(verified against pretty-printed expected output) for a program exercising every
grammar construct; a handful of negative tests confirm sane diagnostics on malformed
input.

**Phase 3 — Semantic Analysis.** Symbol tables/scoping, name resolution, full static
type checking, trivial constant folding. *DoD:* type errors, undeclared identifiers,
and scope violations are all caught with correct source locations; a typed AST is
available for lowering.

**Phase 4 — MIR + LLVM Backend (the big milestone).** MIR design and lowering from the
typed AST; `CodegenBackend` interface; `LLVMBackend` implementation; object emission
via `TargetMachine`; a linking step; a working `anvilc` CLI. *DoD:* a minimal Anvil
program (integer arithmetic plus a call into libc for output) compiles end-to-end and
runs correctly on the host. This is the "it's a real compiler now" checkpoint.

**Phase 5 — Feature Completion.** Structs, arrays, pointers, all control flow, function
pointers, modules/imports, `extern`/FFI into libc, a minimal stdlib (I/O, strings,
memory). *DoD:* every item in §6.4 is implemented and covered by golden tests; a
nontrivial multi-file Anvil program (a small data structure plus algorithm) compiles
and runs correctly.

**Phase 6 — Tooling & Cross-Compilation.** `--emit=ast|mir|llvm-ir|obj`, `-O0..3`,
`--target=<triple>`, better diagnostics. *DoD:* the same Anvil source cross-compiles to
at least two distinct target triples and the resulting binaries run correctly
(emulator/CI acceptable for the non-host target).

**Phase 7 — Self-Hosting Port.** Port lexer → parser → sema → MIR lowering into Anvil
itself, compiled by Stage 0. *DoD:* a Stage 1 `anvilc`, written substantially in Anvil,
builds via Stage 0 and passes the full existing test suite.

**Phase 8 — Bootstrap Verification.** Scripted Stage 0 → Stage 1 → Stage 2 build with
automated comparison of Stage 1 vs. Stage 2 output. *DoD:* Stage 1 and Stage 2 binaries
are behaviorally identical across the full test suite (bit-identical object code is a
stretch goal, not a requirement).

## 10. Engineering Practices

- Testing: unit tests per pipeline stage (Catch2 or GoogleTest — pick one), golden
  end-to-end tests (`.anv` source + expected stdout/exit code), and explicit
  negative/diagnostic tests.
- Docs: `ARCHITECTURE.md`, `DECISIONS.md`, `LANGUAGE_REFERENCE.md` stay current as
  living documents.
- Commits: one logical change per commit, with descriptive messages; avoid multi-phase
  mega-commits.
- Diagnostics as first-class: source spans thread through every stage starting at the
  lexer — never bolted on later.

## 11. Definition of Success

- [ ] `anvilc` builds cleanly via CMake + LLVM.
- [ ] A representative Anvil program using structs, pointers, arrays, control flow, and
      libc FFI compiles and runs correctly.
- [ ] Cross-compilation to a second target triple works and is tested.
- [ ] `CodegenBackend` is a real abstraction with exactly one concrete implementation
      (`LLVMBackend`), and no MIR/frontend code depends on LLVM types.
- [ ] `LANGUAGE_REFERENCE.md` describes a complete, unambiguous grammar and semantics
      for the shipped subset.
- [ ] A Stage 1 self-hosted `anvilc` (or a substantial, documented subset) builds under
      Stage 0 and passes the test suite.
- [ ] `ARCHITECTURE.md` and `DECISIONS.md` accurately reflect the system as actually
      built.
