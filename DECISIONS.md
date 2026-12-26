# Anvil — Decision Log

Append-only log of design and engineering decisions, with rationale. Newest entries at
the bottom. Each entry has a status: **accepted** (binding until explicitly superseded)
or **directional** (a chosen direction whose details will be finalized in a later phase;
noted with the phase that finalizes it).

---

## D-0001 — Keep the working names: Anvil, `.anv`, `anvilc` (2026-07-19)

**Status:** accepted

The project charter uses "Anvil" / `.anv` / `anvilc` as concrete placeholder names and
permits renaming. Renaming buys nothing; consistency and momentum matter more. The names
are kept everywhere: repo docs, C++ namespace `anvil::`, binary `anvilc`, file extension
`.anv`. The repository directory happens to be named `ai-language`; that is cosmetic and
does not affect any tooling.

## D-0002 — Pin LLVM 22.1.5 (official windows-msvc release archive) (2026-07-19)

**Status:** accepted

- The Stage 0 compiler builds against **LLVM 22.1.5** exactly, using the official
  `clang+llvm-22.1.5-x86_64-pc-windows-msvc.tar.xz` development distribution
  (headers, static `.lib`s, `lib/cmake/llvm` CMake package). LLVM's C++ API is not
  stable across majors, so the pin is recorded here and in ARCHITECTURE.md, and API
  usage is verified against 22.x headers.
- Rationale for 22.1.5 specifically: it is the current stable series named by the
  charter, and the host machine's installed LLVM toolchain (`clang-cl`) is the very
  same version, so compiler and libraries stay coherent.
- **Containment rule:** all use of LLVM's C++ API lives under
  `compiler/{include,src}/**/backend/llvm/`. Nothing in diagnostics, lexer, parser,
  AST, sema, MIR, or the driver may include an LLVM header. This is the portability
  boundary from the charter, and it is also what keeps a future self-hosted compiler
  able to drive LLVM through the stable `llvm-c` C API without redesign.

## D-0003 — Host toolchain: clang-cl + Ninja + MSVC environment, /MT, RelWithDebInfo, no RTTI (2026-07-19)

**Status:** accepted

- The Stage 0 compiler is built with **clang-cl 22.1.5** (MSVC ABI) and **Ninja**,
  inside the Visual Studio x64 developer environment (imported by `tools/build.ps1`,
  which locates VS via `vswhere`). Using the same clang version as the LLVM libraries
  eliminates header/compiler compatibility risk.
- The official LLVM Windows release libraries are **Release, static CRT (/MT), RTTI
  off, assertions off**. To link them cleanly, the whole project builds with
  `CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded` (/MT) and `/GR-` (RTTI disabled).
  Verified against the archive's `.lib` linker directives (`/DEFAULTLIB:libcmt`).
  Consequence: a Debug (`/MTd`) configuration cannot link against these LLVM libs;
  the standard dev configuration is **RelWithDebInfo** (optimized, with symbols).
  This mirrors how LLVM itself is usually developed.
- We do not use RTTI or exceptions in the compiler codebase (LLVM's own convention,
  and required for safe linking against no-RTTI LLVM). `/EHsc` stays on for standard
  library correctness, but compiler code must not throw.

## D-0004 — Unit test framework: Catch2 v3, vendored amalgamated (2026-07-19)

**Status:** accepted

Catch2 v3.8.0's two amalgamated files are vendored at `tests/vendor/catch2/`. Rationale:
the charter offers Catch2 or GoogleTest; vendoring two files means zero
network/`FetchContent` dependency at configure time, no submodules, and identical
behavior on any machine. Golden (end-to-end) tests are a separate harness introduced in
Phase 4 and do not use Catch2.

## D-0005 — Lexical identity: `#` comments, newline-terminated statements, ASCII identifiers (2026-07-19)

**Status:** accepted (binding for the Phase 1 lexer)

- **Comments:** `#` to end of line. No block comments in v1 (fewer lexer edge cases;
  revisit only if a real need appears).
- **Statement termination:** statements end at newline. The lexer performs Go-style
  terminator insertion: a newline yields a `Terminator` token only when the previous
  token can legally end a statement (identifier, literal, `)`, `}`, `]`, `^`, `return`,
  `break`, `continue`, `true`, `false`, and the primitive type keywords). Otherwise the
  newline is whitespace, which gives natural line continuation after operators, commas,
  and opening brackets. `;` is also accepted as an explicit terminator (useful for
  one-liners) but is not idiomatic.
- **Source encoding:** UTF-8. Identifiers are ASCII (`[A-Za-z_][A-Za-z0-9_]*`) in v1;
  arbitrary UTF-8 is allowed in comments and string literals. Simplicity now; Unicode
  identifiers are a possible future extension.

## D-0006 — Declaration syntax: the name-first `:` / `:=` / `::` family (2026-07-19)

**Status:** accepted

All declarations lead with the name, and the second token tells you what kind of
declaration it is:

```anvil
count: i32 = 10      # typed variable
count := 10          # type-inferred variable
LIMIT :: 512         # compile-time constant
Point :: struct { }  # type definition (a constant binding to a type)
main  :: fn() { }    # function definition (a constant binding to a function)
```

Rationale: one coherent scheme covers variables, constants, types, and functions;
it is genuinely distinct from C (charter requirement); and it is proven parseable
(Odin/Jai lineage — `name` `:` … forms need only two tokens of lookahead). This choice
is the backbone of Anvil's syntactic identity; per-construct grammar details are
specified in LANGUAGE_REFERENCE.md as they are implemented.

## D-0007 — Mutability and initialization: mutable variables, `::` constants, zero-init by default (2026-07-19)

**Status:** accepted

- Variables (`:` / `:=` declarations) are **mutable**, as in C. There is no `let`/`mut`
  split in v1: the simplicity of one variable kind outweighs the safety of
  immutable-by-default at this language's level, and `::` already provides immutable
  compile-time constants. Revisit (as a non-breaking extension) after self-hosting.
- A variable declared without an initializer (`buf: [64]u8`) is **zero-initialized**.
  Predictable-by-default beats C's undefined reads; the cost is trivial on modern
  targets. An explicit opt-out for hot paths (e.g. `= ---`) is a possible future
  extension, considered only if profiling ever justifies it.

## D-0008 — Core type syntax: `^T` pointers with postfix deref, `[N]T` arrays, `[]T` slices, `~` for xor (2026-07-19)

**Status:** accepted

- Pointer type: `^T`. Address-of: `&x`. Dereference: **postfix** `p^`, so member access
  chains without parentheses: `p^.next^.value` (vs C's `(*(*p).next).value`).
- Array type: `[N]T` (fixed size N, a value type). Slice type: `[]T` — pointer + length,
  the building block for strings (`str` is byte-slice-like; exact definition lands with
  the string design in Phase 5).
- Function type (function pointers): `fn(T, U) -> R`.
- Because `^` is taken by pointers, bitwise **xor is `~`** (binary), and `~` is also
  bitwise complement (unary) — same resolution Odin uses. `&`/`|` remain and/or;
  shifts are `<<`/`>>`. Logical operators stay `&&`, `||`, `!` and comparisons stay
  `==`, `!=`, `<`, `<=`, `>`, `>=`: familiarity there pays, distinctiveness is spent
  where it buys real ergonomics. No `++`/`--`.

## D-0009 — Error handling direction: no exceptions; `choice`-based results (2026-07-19)

**Status:** directional (finalized in Phase 5 with the stdlib I/O design)

The language has no exceptions/unwinding (charter). Tagged unions (`choice`) are a v1
feature, so the idiomatic error convention will be result-style `choice` return types
for fallible operations, with plain integer codes at FFI boundaries. The concrete
stdlib shape (and any sugar) is decided when file I/O lands in Phase 5 and will be
logged as its own entry.

## D-0010 — Lexer mechanics (2026-07-19)

**Status:** accepted (implemented in Phase 1)

- **Pull lexer, one per file.** `Lexer::next()` over a `SourceManager` buffer; no
  lexer-owned state survives a file, which keeps the door open for parallel per-file
  lexing later.
- **No error tokens.** Malformed input produces a located diagnostic plus best-effort
  recovery (skip the bad character / finish the literal); the token stream stays clean
  so the parser never has to handle an "error" kind. At most one diagnostic per numeric
  literal to avoid cascades.
- **`;` lexes to the same `Terminator` kind as an inserted newline terminator**, so the
  parser has exactly one notion of "end of statement". Consecutive terminators collapse
  at the lexer level (blank lines, `;` + newline).
- **End of file inserts a final terminator** when the last token can end a statement,
  so files without trailing newlines parse identically.
- **Consequence documented in the reference:** opening braces must share a line with
  their header (no Allman style), because identifiers/type names end statements.

## D-0011 — Parser & AST mechanics (2026-07-20)

**Status:** accepted (implemented in Phase 2)

- **Variant-based AST.** Nodes are plain structs grouped into four categories
  (`TypeExpr`, `Expr`, `Stmt`, `Decl`), each a `Span` + `std::variant`, visited with
  `std::visit`. Chosen over an OOP visitor hierarchy (charter offers either): no
  virtual boilerplate, and exhaustive visitation is checked at compile time — adding a
  node kind breaks every visitor that fails to handle it. Recursion goes through
  `unique_ptr`; sema will annotate rather than rebuild.
- **The S-expression pretty-printer is the test oracle.** Deterministic output (types
  and expressions inline; blocks/control flow/declarations one child per line) compared
  as exact strings in parser tests. This is the "verified against pretty-printed
  expected output" mechanism the Phase 2 DoD requires.
- **Error recovery:** expressions never fail hard (a diagnostic plus a placeholder
  node); statements synchronize to the next `Terminator` (stopping at `}` for the
  enclosing block); the top level additionally consumes stray `}` and guarantees
  forward progress. Result: several independent, correctly located errors per file.
- **Struct literals in conditions:** `if`/`while`/`for`/`match` headers parse with
  struct literals disabled (re-enabled inside any parenthesized/bracketed
  subexpression), resolving the `if x == T{...} {` ambiguity the same way Go does;
  the reference tells users to parenthesize.
- **Cuddled `else`.** `else` must share a line with the preceding `}` — the inserted
  terminator after `}` would otherwise end the `if` statement. The parser emits a
  targeted diagnostic for the Allman-style spelling.
- Consciously deferred to Phase 3+: cast syntax (needs the type system), local `::`
  constants, and all semantic validation (lvalue checks, pattern arity, const-ness of
  array sizes).

## D-0012 — Sema architecture: side-table typed AST, literal adaptation, `cast(T, x)` (2026-07-20)

**Status:** accepted (implemented in Phase 3)

- **The typed AST is the parse AST plus side tables.** `SemaResult` maps node
  addresses (stable after parsing) to types, symbol references, and resolved type
  annotations. Rationale: `ast::` stays free of sema types, so the dependency
  direction (diagnostics ← lexer ← ast ← sema) holds in the include graph, and MIR
  lowering consumes AST + `SemaResult` together. Types are interned in a
  `TypeContext`, so type equality is pointer equality.
- **No implicit conversions, with literal adaptation.** Operand and
  assignment/argument/return types must match exactly. Integer/float literals (and
  named `::` constants, which deliberately behave like literals) adapt to an expected
  type when the value fits; defaults are `i32`, `f64`, `u8` (chars). This keeps
  `x: u8 = 255` and `n * factorial(n - 1)` natural without opening the C promotion
  trapdoor.
- **`cast(T, expr)` is the only conversion.** Legal: numeric↔numeric (plus
  bool→numeric), pointer↔pointer, pointer↔`usize`/`isize`. Chosen as a builtin call
  form: unambiguous to parse, uniform for numeric and pointer casts, and greppable.
- **Interim string typing.** Until the Phase 5 `str`/slice design, a string literal
  types as `^u8` and codegen appends a NUL, so libc FFI works from Phase 4 on. This
  entry is expected to be superseded in Phase 5.
- **Match rules (v1):** integer scrutinees require a `_` arm; choice scrutinees need
  all cases or `_`; a bare case pattern ignores the payload, a parenthesized one must
  bind the exact arity; duplicates are errors. Return-path analysis is conservative
  (documented in LANGUAGE_REFERENCE §6.5).
- **Constant folding** is untyped u64 arithmetic with wraparound, used for array
  sizes, `::` initializers, and global initializers (which must be constant
  expressions — no static constructors, ever).

## D-0013 — MIR shape: non-SSA three-address form over explicit stack slots (2026-07-20)

**Status:** accepted (implemented in Phase 4)

- **Register-based three-address instructions, but *not* SSA.** Every function owns
  stack `Slot`s (locals and parameters) and all variable traffic goes through explicit
  `Load`/`Store`; virtual registers are assigned once per instruction, so **there are
  no phi nodes**. Rationale: phi construction is the single fiddliest part of a
  from-scratch SSA builder, and it buys nothing here — LLVM's `mem2reg` (which runs
  even in the O0 pipeline) reconstructs SSA perfectly. Verified: `--emit=llvm-ir -O2`
  on the golden program shows every slot promoted and calls tail-called. A future
  non-LLVM backend can either consume the memory form directly or run its own
  promotion.
- **Zero-initialized slots** implement D-0007 at one place: the backend stores a null
  value into every slot at entry, then overwrites parameter slots with arguments.
- **`usize`/`isize` stay symbolic in MIR.** Only the backend, holding a target triple
  and data layout, turns them into a concrete width. Same for `Cast`/`IntCast`: MIR
  records *what conversion was meant* plus the source type (`auxType`) for
  signedness, and the backend picks trunc/sext/zext once widths are known. This is
  what keeps one MIR module valid for every target.
- **Short-circuit `&&`/`||` lower to a temp slot plus a branch**, not to a select:
  it preserves the "don't evaluate the RHS" semantics exactly, and mem2reg turns it
  back into a phi.
- **Unreachable-block pruning.** Statement lowering opens a fresh block after every
  terminator, which strands empty orphans. A reachability pass drops them and
  renumbers (preserving order) so `--emit=mir` output is readable and golden MIR
  tests are stable.
- **Phase 4 scope is enforced, not assumed:** aggregates and `match` produce a real
  diagnostic ("… not supported by code generation yet (Phase 5)") rather than wrong
  code. Sema still type-checks them fully.

## D-0014 — Windows toolchain: retarget the LLVM release's baked-in DIA SDK path (2026-07-20)

**Status:** accepted

The official `clang+llvm-22.1.5-x86_64-pc-windows-msvc` release embeds the absolute
DIA SDK path of the machine that built it —
`C:/Program Files/Microsoft Visual Studio/2022/Enterprise/DIA SDK/lib/amd64/diaguids.lib`
— in `LLVMDebugInfoPDB`'s `INTERFACE_LINK_LIBRARIES`. That path does not exist on any
other developer machine, and because it arrives as a raw absolute path (not a target),
Ninja fails with "missing and no known rule to make it" as soon as anything pulls in
`codegen`.

The root `CMakeLists.txt` walks `LLVM_AVAILABLE_LIBS` after `find_package(LLVM)` and
rewrites any nonexistent `diaguids.lib` entry to the local DIA SDK (located through
`VSINSTALLDIR`, which `tools/build.ps1` sets), dropping it if the host has none.
Chosen over the alternatives — patching files under `Program Files` (invasive, needs
admin) or building LLVM from source (hours) — because it is local to our build, prints
what it did, and degrades gracefully.

## D-0015 — Linking by shelling out to a C toolchain driver (2026-07-20)

**Status:** accepted (revisit in Phase 6+)

`anvilc` links by running `clang`/`gcc`/`cc` (overridable with `ANVIL_CC`, and a
`clang` sitting next to `anvilc` wins), passing `--target=` through for
cross-compilation. This follows the charter's advice to start with the system linker:
the C driver knows where the platform's CRT, startup objects, and default libraries
live, which is exactly the knowledge we would otherwise have to hardcode per platform.
Linking `lld` in directly stays open for later (it would make the toolchain
self-contained, which matters most for bootstrapping on unusual hosts) — the seam is
`platform::findLinkerDriver()` plus the single `link()` helper in the driver.

Consequence recorded honestly: an Anvil *executable* currently requires a C toolchain
on the machine. `--emit=obj`, `--emit=asm`, `--emit=llvm-ir` and `--emit=mir` do not.

## D-0016 — Editor tooling: the compiler is the language server's brain (2026-07-22)

**Status:** accepted

- **`anvilc --check --diagnostics=json` is the machine interface for tools.**
  `--check` runs parse + sema and stops *before* MIR lowering — deliberately, so
  features that type-check but don't code-generate yet (structs, `match`, … until
  Phase 5) never produce false errors in an editor. The JSON envelope is versioned
  (`{"version":1,"diagnostics":[...]}`), goes to stdout, uses 1-based lines/columns
  with exclusive ends, and span-less diagnostics simply omit the position fields.
  Covered by the `driver.check_json` CTest. The driver was restructured so
  diagnostics are collected through the whole pipeline (including linker failures)
  and printed exactly once, in either format.
- **The VS Code extension (`tools/vscode-anvil/`) keeps language smarts out of
  TypeScript.** Diagnostics come from the real compiler over the JSON interface
  (buffer → temp file → `--check`, debounced 250 ms). Only lexical conveniences are
  computed in the server — document symbols (a scan of the name-first declaration
  grammar, which makes this reliable), completion (keywords/types/snippets/document
  words), and hover docs for keywords and primitive types. When the compiler later
  grows a query mode (definitions, references), the server swaps to it without
  changing its LSP surface.
- **Syntax highlighting is a TextMate grammar** mirroring LANGUAGE_REFERENCE.md §2
  exactly (same keyword set, escapes, numeric forms). Capitalized identifiers scope
  as types and SCREAMING_CASE as constants — conventions the stdlib will follow.
- **Tested at the protocol level:** `npm test` spawns the compiled server over
  stdio and asserts real LSP traffic (diagnostics appear with correct ranges,
  clear after an edit, symbols/completion/hover, `${workspaceFolder}` substitution
  in `anvil.compilerPath`, clean shutdown) against the actual `anvilc` binary.

## D-0017 — Aggregates: memory-form values, `Choice.Case` construction, `str` slices (2026-07-22)

**Status:** accepted (implemented in Phase 5)

- **Aggregate values live in memory.** A MIR register of struct/choice/array/slice
  type holds a *pointer to storage*; aggregates move with `MemCopy`, clear with
  `MemZero`, and members are addressed with `FieldAddr`. This gives one uniform rule
  for rvalues and lvalues (`f().x` and `p.x` address the same way) and needs no
  first-class aggregate SSA values.
- **Calls: caller-copy + hidden result pointer.** Aggregate arguments are copied by
  the caller into a temp the callee then owns (byval semantics); aggregate returns
  write through a leading hidden pointer (sret-style), allocated in the caller's
  entry block so loops don't grow the stack. This is Anvil's *internal* convention —
  deliberately **not** the platform C struct ABI. Consequence, enforced by sema:
  **extern functions cannot take or return aggregates by value**; C FFI passes
  pointers, which is what real C APIs want anyway. Full C struct ABI compatibility is
  a possible later extension.
- **Choice layout and construction.** A choice is `{u32 tag, payload}`, the payload
  sized for the largest case and 8-aligned; each case's payload is a
  compiler-synthesized anonymous struct, so payload members reuse struct field
  addressing. Construction reuses existing syntax: `Shape.Circle(1.5)` /
  `Shape.Empty` — field/call notation on the *type name*, no new grammar. Bare
  payload cases must not be called; payload cases must be. `match` lowers to tag
  compare chains (LLVM turns them into switches when profitable) with per-arm binder
  slots.
- **`str` is the builtin name for `[]u8`.** Slices are `{ptr, len}` headers with
  writable `.ptr`/`.len` members — hand-assembly is the v1 construction story and
  makes re-slicing trivial. String literals type as `str` and adapt to `^u8`
  (NUL-terminated) where one is expected, exactly like integer-literal adaptation;
  both forms share one interned global. Supersedes D-0012's interim `^u8` typing.
- **No `null` literal in v1:** pointer null tests are spelled
  `cast(usize, p) == 0`. Revisit if it proves too noisy.

## D-0018 — Module system v1: whole-program, one module per file (2026-07-22)

**Status:** accepted (implemented in Phase 5)

- **One `.anv` file = one module**; the declared `module a.b` name must match how it
  is imported. `use a.b` maps to `a/b.anv`, searched in order: the importing file's
  directory, the root file's directory, each `ANVIL_PATH` entry (`;`-separated),
  then the stdlib next to the compiler (`<exe>/../../stdlib` in the build tree,
  `<exe>/stdlib` installed). The last path segment becomes the alias:
  `use std.io` → `io.println(...)`, `io.ReadResult`, `io.ReadResult.Ok(x)`.
- **Whole-program compilation:** the driver loads the transitive import graph
  (cyclic imports are errors, per the reference), sema analyzes all files together
  (so cross-module references never need forward declarations), and one MIR module
  is emitted. Separate compilation is a later concern; the seam would be serializing
  module interfaces, and nothing here forecloses it.
- **Everything is exported** in v1 — no `pub`/private. Acceptable for a stdlib-sized
  ecosystem; visibility is a future extension.
- **Link names:** non-extern functions and globals get `<module>.<name>` symbol
  names (LLVM accepts dots), keeping symbols unique across modules. `extern`
  functions keep their C names — and duplicate extern declarations across modules
  share one LLVM declaration. The root module's `main` stays `main` for the C
  runtime.
- Known v1 gap, on purpose: cross-module *struct literals* (`io.Point{...}`) don't
  parse — construct via a function in the owning module. Recorded here so it's
  deliberate, not accidental.
- *Superseded:* module-qualified constants originally did not literal-adapt. That
  turned out to be untenable the moment real Anvil code used a module of constants
  (every `token.K_*` compared against a `u32` failed for no visible reason), so
  qualified constants now adapt exactly as unqualified ones do (D-0022).

## D-0019 — Cross-compilation: wasm32 as the proving target, target-aware linking (2026-07-23)

**Status:** accepted (implemented in Phase 6)

- **wasm32 is the second target.** The Phase 6 DoD needs a second triple whose
  binaries actually *run*. wasm32 wins on this machine: it is a genuinely different
  architecture (**32-bit pointers**, so it exercises the symbolic `usize`/`isize`
  design of D-0013 rather than re-testing x86 under another name), `wasm-ld` ships
  with the pinned LLVM, and Node executes the result with no emulator to install.
  Codegen needed *no* changes — `--target=wasm32-unknown-unknown` already produced a
  correct object with a `p:32:32` data layout, which is the strongest evidence that
  the portability boundary is real.
- **wasm is freestanding here.** No libc, no `_start`: `anvilc` links wasm targets
  with `wasm-ld --no-entry --export=main --allow-undefined`, so `extern`
  declarations become imports the embedder supplies and the embedder calls `main`
  itself. Chosen over a WASI sysroot because it needs no third-party download and
  keeps the FFI story honest — the *same* `extern fn putchar` binds to libc on the
  host and to an import on wasm.
- **Linking is target-aware, with an escape hatch.** Native targets keep going
  through a C toolchain driver (D-0015), which knows where the platform CRT lives;
  wasm targets go straight to `wasm-ld` (overridable with `ANVIL_WASM_LD`), because
  there is no C runtime to find. Anything the driver does not model is reachable
  through **`-Xlink <arg>`** passthrough, so an unusual target never becomes a wall.
- **`--print-targets`** lists what the build supports, as a `CodegenBackend` query —
  the driver still never sees an LLVM type.
- **Known limitation, recorded rather than hidden:** sema is target-independent by
  design (one typed AST feeds every target), so `usize`/`isize` literals are
  range-checked against 64 bits. A program whose `usize` constant exceeds 2³²−1
  type-checks but truncates on a 32-bit target. Fixing this properly means
  target-aware literal checking, which would couple sema to a triple; deferred
  deliberately.
- **Whole-program compilation gives no cross-module dead-code elimination**, because
  every Anvil function has external linkage. Importing a module therefore drags its
  `extern` declarations into the link. Giving non-`main` functions internal linkage
  would enable DCE (and inlining) and is the obvious future optimization; it is left
  out of Phase 6 to avoid changing linkage semantics while proving cross-compilation.

## D-0020 — Diagnostic quality: secondary notes, typo suggestions, summary (2026-07-23)

**Status:** accepted (implemented in Phase 6)

- **Notes are secondary spans on one diagnostic, not separate diagnostics.**
  `Diagnostic` gained a `notes` vector, attached through a chaining builder
  (`error(...).note(...)`) that stores an *index*, so it survives reallocation of
  the diagnostic list. An error plus "previous declaration here" is one problem with
  two locations — modelling it as two top-level diagnostics would double-count
  errors and confuse editors.
- **Where notes point:** redeclarations and duplicate parameters/fields point at the
  first declaration; argument type mismatches point at the parameter that set the
  expectation; unknown-field errors point at the struct declaration.
- **Typo suggestions** ("did you mean 'count'?") use capped Levenshtein distance over
  the names actually visible in scope, filtered by kind (a type typo suggests types,
  not variables). The budget scales with length and is **zero for names of one or
  two characters** — every short name is within distance 1 of every other, so
  guessing there is noise. This is checked both ways in the tests: close typos get a
  suggestion, distant and very short ones do not.
- **`renderAll` ends with "N errors generated."**, matching the convention users know
  from clang/gcc. Warnings do not count toward it.
- Notes flow through the whole tooling chain: the JSON diagnostics interface (D-0016)
  gained a `notes` array, and the language server maps them to LSP
  `relatedInformation`, so the editor shows them as clickable secondary locations.
  Deliberately *not* done: terminal colors — the payoff is cosmetic and Windows
  console VT handling adds failure modes to what is currently plain, pipeable text.

## D-0021 — `sizeof(T)`, resolved by the backend (2026-12-25)

**Status:** accepted (implemented as the first step of Phase 7)

Added because **self-hosting requires it**. A compiler needs growable arrays of
structs — a token buffer, an AST node arena — and until now nothing in the
codebase allocated one: every allocation in `stdlib/` and `tests/` is either raw
bytes or a hand-written `* 4` for `i32`. Writing `[]Token` portably was
impossible, because a struct's size depends on field layout *and* on the target.
That made `sizeof` a genuine prerequisite for Phase 7 rather than a convenience,
so it is being added before the lexer port rather than worked around inside it.
It also closes the hazard called out in the user guide, where a hand-computed
`Node` size of 16 is correct on a 64-bit host and wrong on wasm32.

- **Spelling:** `sizeof(T)` — a type-argument form, mirroring `cast(T, expr)`
  (D-0012), so the two builtins that take a type look alike. It takes a *type*,
  never an expression; `sizeof(x)` for a variable `x` does not parse. One
  obvious form beats two.
- **Type:** `usize`, for every `T`. It is an ordinary value, not a literal, so it
  deliberately does **not** adapt to other integer widths the way literals do —
  `n: i32 = sizeof(i32)` is an error. Adapting would have meant silently
  truncating a size on a 32-bit target.
- **Resolved at the backend, not in sema.** This is the interesting part: a size
  is target-dependent, and MIR is target-independent, so folding it to a
  constant during lowering would break the portability boundary (D-0013). MIR
  instead carries a symbolic `SizeOf` instruction naming the measured type, and
  the LLVM backend turns it into a constant from the chosen target's data
  layout — exactly how `usize` width and `IntCast` extension are already
  handled. Verified end to end: one source, one MIR module, `sizeof(Node)` is 16
  on x86-64 and 8 on wasm32.
- **Tested** by `cross.sizes`, which asserts only target-*independent*
  relationships (`sizeof(^T) == sizeof(usize)`, arrays are element size times
  length, a struct is at least the sum of its fields). That lets the
  cross-compilation harness require the host and wasm32 runs to agree while
  still genuinely exercising `sizeof` on each.
- **Not added:** `alignof`, or `sizeof` of an expression. Neither is needed to
  write the compiler, and both can be added compatibly later.

## D-0022 — Stage 1 begins with the lexer, proven by token-stream diffing (2026-12-25)

**Status:** accepted (Phase 7, first increment)

The charter's bootstrap order is lexer → parser → sema → MIR lowering, lexer
first because it is the most mechanical and lowest risk. The open question was
how to *know* the port is faithful before any of it can compile a program.

- **The proof is a differential test, not a unit-test rewrite.** Stage 0 gained
  `anvilc --emit=tokens`, and the Anvil lexer plus a dumper
  (`self-host/main.anv`) prints the same format. `bootstrap.lexer_diff` builds
  the Anvil lexer with Stage 0 and requires byte-identical token streams on
  every `.anv` file in the tree. That is a far stronger statement than a
  hand-written test suite: the two implementations are compared on thousands of
  real tokens, including **the Anvil lexer's own 684-line source**, which it
  lexes correctly.
- **The dump format is byte-offset based**, `<Kind> <begin>-<end>[ payload]`.
  Offsets rather than line/column removes a whole class of divergence that has
  nothing to do with lexing. Payloads cover integer and character values and
  escaped string text; **float values are deliberately omitted**, because
  matching `printf("%g")` in two languages would test formatting rather than
  lexing. Float *spans* and kinds are still compared, and float value parsing
  stays covered by the Stage 0 unit tests.
- **Token emission runs before the parser.** A file with syntax errors still
  has a well-defined token stream, and some of the most interesting lexer
  inputs (`1..5`, `5.`) are deliberately not parseable. The corpus under
  `tests/bootstrap/corpus/` exercises what real sources do not reach: every
  operator including the three-character ones, all numeric bases with
  underscores, every escape, and terminator insertion.
- **Scope of this increment.** The Stage 1 lexer recognizes every token kind
  faithfully and recovers from malformed input the same way Stage 0 does, but it
  *counts* errors rather than formatting diagnostics — spans, messages, and
  notes stay with Stage 0 for now. That is enough for the parser port to build
  on, and keeps this increment reviewable.
- **Two language gaps surfaced while writing it**, both fixed rather than worked
  around: `sizeof` (D-0021), without which a growable array of `Token` could not
  be allocated portably, and module-qualified constants not adapting to the
  expected type, which made every `token.K_*` comparison against a `u32` fail
  for no visible reason. Writing the compiler in its own language is already
  paying for itself as a language test.

## D-0023 — Stage 1 parser: flat node arena, verified by AST diffing (2026-12-25)

**Status:** accepted (Phase 7, second increment)

- **A flat node arena, not a tree of tagged unions.** Stage 0 uses
  `std::variant` per node category (D-0011). Anvil has no variants and no
  generics, so the Stage 1 AST takes the other classic compiler shape: one
  growable array of uniform `Node`s, with children referenced by index into a
  shared child list. No per-node allocation, and the printer becomes a simple
  index walk. Index 0 is the null node, so 0 doubles as "absent" for optional
  children (a missing return type, an `if` with no `else`).
- **Children are built on a scratch stack and drained on completion.** The
  first attempt had one shared child array, which silently let an outer node
  absorb every child its inner nodes had already pushed — the AST diff caught
  it immediately, as a flood of spurious `(?decl)` siblings. Nodes now collect
  children on a scratch stack and `finish()` moves that group into the
  permanent list, so nesting behaves as a stack of child groups.
- **Verified the same way as the lexer:** `bootstrap.stage1_diff` compares both
  the token stream and the AST against Stage 0 on every `.anv` file in the
  tree, which includes the Stage 1 parser's own 1,237-line source. Two
  normalizations, both deliberate and both narrow:
  - Stage 0 prints the AST of *every* module in the import graph, root first,
    while the Stage 1 dumper parses a single file. Only the root block is
    compared; module resolution is not part of this increment.
  - Float literal values are elided on both sides, for the same reason the
    lexer dump omits them: Stage 0 prints `%g` of the parsed double, and
    matching printf across two languages would test formatting rather than
    parsing. Position and kind are still compared.
- **The corpus is part of the proof.** A negative control — deliberately giving
  `*` the precedence of `+` — initially passed, because *no source in the tree
  contained an unparenthesized `a + b * c`*. The test was only as good as its
  inputs. `tests/bootstrap/corpus/expressions.anv` now writes out every
  precedence level and associativity case in an order where getting it wrong
  reshapes the tree, plus every expression, statement, and type form; with it
  in place the same control fails with a precise one-line report. Worth
  remembering for the sema and lowering ports: a differential test needs
  inputs that can distinguish.
- **Error handling is thinner than Stage 0's on purpose.** Errors are counted
  and recovery skips to the next terminator, but no diagnostics are formatted.
  Stage 0 prints no AST at all for a file that fails to parse, so the diff only
  ever compares files that parse cleanly; what the Stage 1 parser must
  guarantee on bad input is termination, not fidelity. Every loop that can see
  malformed input checks that the cursor advanced.

## D-0024 — Stage 1 sema: index-keyed results, verified by a typed-AST dump (2026-12-25)

**Status:** accepted (Phase 7, third increment)

- **The oracle had to be built first.** Tokens and ASTs already had dumps to
  compare against; a type checker's output is side tables, which nothing
  printed. Stage 0 gained `--emit=types`, a flat dump — `D`/`V`/`F`/`C` lines
  for declared symbols and members, `E <begin>-<end> <type>` for every
  expression — emitted in a fixed pre-order walk. The walk can be that simple
  precisely *because* the ASTs are already proven identical (D-0023), so both
  sides visit the same nodes in the same order.
- **Results are arrays indexed by AST node id**, where Stage 0 needs hash maps
  keyed by node address. That is the dividend of the flat arena from D-0023:
  `expr_types[node]` and `node_syms[node]` are plain parallel arrays.
- **Types are interned in a flat table and identity is the index**, giving the
  same property as Stage 0's pointer equality — type equality is `==` on a
  `u32`. Nominal types get a fresh id per declaration and are never interned.
- **Scope: a single module.** Cross-module resolution needs the driver to load
  the import graph, so files with `use` are skipped by the diff; 12 of the 26
  sources qualify, and they are the dense ones — structs, choices with `match`
  and binders, slices, `sizeof`, casts, pointer arithmetic, literal
  adaptation, every control-flow form. 1,661 lines of type annotations agree
  exactly. Cross-module resolution is the next slice.
- **`?` in the dump is expected, not a failure.** Constant initializers are
  *folded* rather than type-checked, on both sides, so they carry no
  expression type — 84 of them in `self-host/token.anv` alone. Making that
  visible seemed better than hiding it.
- **The dump caught a bug the AST diff could not.** Composite nodes in the
  Stage 1 parser never set their `end` span, which the AST comparison missed
  because the AST printer does not print spans. The type dump prints them, so
  it surfaced immediately. The fix also had to reproduce Stage 0's two
  different span rules: most composite nodes end at the last token consumed,
  but a binary or unary expression *merges its operands' spans* — and a
  parenthesized operand's span stops before the closing paren, so using the
  last token would overshoot by one.
- **The negative control was run deliberately this time** (see D-0023 for why):
  disabling integer-literal adaptation produces 7 mismatches with precise
  line-level reports.

## D-0025 — MIR lowering in Anvil, verified against `--emit=mir`

**Context.** The fourth Phase 7 slice ports target-independent lowering:
`self-host/{mir,lower}.anv`, driven by `self-host/main.anv --mir`. Unlike the
sema slice, the oracle already existed — `anvilc --emit=mir` — so Stage 0
needed no new dump mode.

**Decision.** `bootstrap.stage1_diff` gains a fourth comparison: on the same 12
import-free files, Stage 1's MIR must match Stage 0's byte for byte, over
`module`/`str`/`global` headers, function signatures, slot tables, block
numbering, and every instruction.

**Consequences and what the port cost.**

- **Instructions live in one flat array, threaded per block.** Lowering appends
  to whichever block is current, and blocks are built interleaved — an `if`
  opens its merge block before its then-block is filled. So per-block windows
  into a shared array cannot work. Each `Block` keeps `first`/`last` indices
  and each `Inst` a `next`, giving O(1) append to any block. Slots and blocks
  *do* use per-function windows, which is safe because functions are lowered to
  completion one at a time.
- **The shared-array bug resurfaced, in a new place.** Call arguments were
  accumulated straight into the module's operand list, but lowering an argument
  emits instructions that append operands of their own, so a nested expression
  silently stole the window — `factorial(v11)` lowered as `factorial(v8)`. This
  is exactly the parser's child-storage bug (D-0023) in different clothing, and
  the fix is the same: a scratch stack with mark/take discipline. **An
  append-only arena cannot be used as if it were per-node storage whenever the
  thing being built can nest.** That now holds twice; it is worth treating as a
  rule for the remaining ports rather than a coincidence.
- **Two real gaps in the earlier slices, both found by this comparison.**
  Stage 1's sema folded initializers for `::` constants but not for global
  `var`s, so every global lowered as `= 0`; and it never synthesized the
  payload struct types that `fieldaddr` names (`Shape.Circle`). Both are
  front-end bugs that the types dump could not see, because neither value
  appears in it — a later stage's differential test earns its keep partly by
  auditing the earlier ones.
- **Synthesized type names needed a second buffer.** `Shape.Circle` is not
  contiguous anywhere in the source, so `types.Table` grew a names arena.
  Types carry a *flag* saying which buffer their name window refers to rather
  than a pointer, because the arena reallocates as it grows — a captured
  pointer would dangle.
- **Float values are compared numerically, not elided.** Stage 0 prints `%g`
  (`2`, `1e+06`); Stage 1 prints the literal's source spelling (`2.0`,
  `1000000.0`). Reimplementing `%g` in Anvil would test formatting rather than
  lowering. The earlier slices elided float values (D-0022, D-0023); doing that
  here would have left the *value* untested, so instead the test parses both
  sides and compares as numbers. That keeps a wrong constant catchable: the
  negative control truncating `2.75` to `2.7` is reported.
- **Unreachable-block pruning had to be reproduced exactly.** Statement
  lowering opens a fresh block after every terminator, so orphans accumulate;
  both sides drop everything unreachable from entry and renumber preserving
  order. Block ids are therefore a *result* of the prune, and any divergence in
  it shows up as a renumbering of the whole function.
- **Negative controls, both precise.** Lowering signed division as unsigned is
  caught at `tests/bootstrap/corpus/expressions.anv` line 77 with the exact
  opcode pair; truncating a float literal's spelling is caught numerically on
  two lines of `float_math.anv`.
- **Scope.** Single module, matching the sema slice. Aggregate returns through
  a hidden `sret` pointer are lowered but not yet exercised by a single-module
  file in the comparison set.

## D-0026 — the MIR text form becomes a serialization, not just a dump

**Context.** Phase 7's Definition of Done is a Stage 1 `anvilc`, written
substantially in Anvil, that builds via Stage 0 and passes the full test suite.
Stage 1 cannot contain a backend — LLVM headers are confined to
`compiler/src/backend/llvm/` by invariant 1 — so the self-hosted compiler has
to hand its MIR to the existing C++ backend. The obvious seam is the MIR text
form, which `bootstrap.stage1_diff` already verifies byte-for-byte.

That seam did not hold: `anvilc --emit=mir` prints a struct or choice as just
its nominal name (`Shape`), while the backend reads `type->fields` and
`type->cases` to lay one out. The dump could be *compared* but not *read*.

**Decision.** Add a `type` section to the module header, emitted by Stage 0 and
Stage 1 alike:

```
module corpus.aggregates
type @Sized = struct { i32, i32 }
type @Inner = struct { i32, Deep }
type @Wrapped = choice { Held(Inner), Pair(i32, i32), Ghost(Unused), Nothing() }
```

Only nominal types are declared. Pointers, arrays, slices and function types
print in full wherever they appear, so a declaration would be redundant.

**Consequences.**

- **Field names are omitted; case names are kept.** MIR addresses fields
  positionally (`fieldaddr v1, Shape.0`), so a field name is surface the
  backend cannot use, and the typed-AST dump already compares names. Case names
  stay because they make the tag order legible and tie each case to its payload
  struct.
- **Declaration order is a walk, not the interning order.** Both stages walk
  the module in print order — globals, then each function's signature, slots
  and instructions — and record a nominal type on first encounter, recursing
  into its fields. Relying on the two type tables interning in the same order
  would have been an unchecked assumption; a shared walk makes the order a
  consequence of the module itself.
- **A reader must create-then-fill.** The walk records a struct *before*
  visiting its fields, so a struct reaching itself through a pointer
  terminates — but that also means a declaration can mention a type declared
  later (`Rect` before `Point`). Two passes — create every named type empty,
  then fill — handles both that and genuine cycles.
- **The negative control failed again, in the same way as D-0023.** Making
  Stage 1 skip a choice case's field types was *not* detected: in every
  existing source, each nominal type is also reachable some other way, because
  a constructed or destructured case puts its payload struct in the instruction
  stream. The distinguishing input is a case that is never constructed and
  never bound, whose payload names a struct found nowhere else —
  `Ghost(Unused)` in `tests/bootstrap/corpus/aggregates.anv`. That is not a
  contrived gap: a choice is sized by its widest payload, so a reader that
  never learns `Unused`'s layout computes the wrong size. With the input added,
  the control fails precisely. **Third time this has happened — a differential
  test's corpus is part of the test, not scenery.**
- **Two unit tests pin the section**, one of which initially tested nothing:
  it asserted "no `type @` lines" against `mirOf`, which prints a single
  *function* and so can never emit them. Rewritten to print the module.

**Still open.** The reader itself (`anvilc --from-mir`) and cross-module
support in Stage 1; both are needed before the Phase 7 DoD is met.

## D-0027 — record the last two backend-required operands in MIR text

**Context.** Writing the `--from-mir` reader surfaced two more places where the
printed MIR was not enough to rebuild a module the backend could consume. Both
are operands the backend reads but the printer dropped:

- `cast.int` — `IntCast` is the one cast kind whose *result* depends on the
  source type. Widths are only known to a backend (`usize`/`isize` are symbolic
  in MIR), so it picks trunc/sext/zext itself, and the extension follows the
  **source** type's signedness via `auxType`.
- `calli` — a direct call recovers its signature from the callee symbol, but an
  indirect call has only a value, and the backend reads `auxType` for the
  function type it must call through.

**Decision.** Print both as a trailing `, <type>`, matching the existing style
of `fieldaddr v1, Shape.0`:

```
v4 = cast.int.i64 v3, i32
v7 = calli v2(v5, v6), fn(i32, i32) -> i32
```

**Consequences.**

- **The source type is printed for `cast.int` only.** Every other kind derives
  entirely from the target, so recording it would be noise —
  `cast.same.i32 v1, i32` says nothing. The asymmetry is deliberate and is the
  reason a round-trip still reprints identically: `auxType` is null after
  reading a cast that never needed it.
- **Unambiguous without changing the line shape.** Operands are always `vN`, so
  a trailing type token cannot be mistaken for one; for `calli` the signature
  follows the closing paren of the argument list, which contains only `vN`.
- **Found by writing the reader, not by the differential test.** The
  stage0/stage1 diff compares two printers, so anything *neither* prints agrees
  perfectly. That is a structural blind spot: a differential test proves the
  stages agree, not that the artifact is complete. Completeness is what the
  round-trip test in D-0028 is for.

## D-0028 — `anvilc --from-mir`: reading MIR text back in

**Context.** With the text form complete (D-0026, D-0027), the Stage 1 front end
needs something to hand its MIR to. `--from-mir` reads MIR text and compiles it,
skipping the front end entirely.

**Decision.** `compiler/src/mir/parse.cpp`, beside the front end rather than
inside a backend, so invariant 1 is untouched — nothing in the reader knows
about LLVM. A parsed module takes exactly the same path to the backend as a
lowered one: the driver's emit-and-link tail is now shared by both.

**Consequences.**

- **Three passes, each needing the previous one complete.** First create every
  named type (empty) and symbol; then fill type layouts and signatures; then
  build function bodies. Two passes were not enough: a call to a function
  defined further down the file read a null signature and crashed. The split
  between "create" and "fill" is forced by D-0026's walk order, which records a
  struct before its fields so pointer cycles terminate, and so can emit a
  declaration naming a type declared later.
- **A parsed module owns its types and symbols.** `ParsedModule` holds a
  `TypeContext` and a `deque<Symbol>`; `Module` is a graph of raw pointers into
  them, and the backend keys its maps on symbol *pointers*, so the reader has to
  synthesize symbols rather than only names. ParsedModule is deliberately
  non-copyable and non-movable.
- **Two properties, not one.** `bootstrap.mir_roundtrip` requires that
  print/read/reprint is byte-identical on every module in the tree **and** that
  every golden test compiled through MIR text produces the same stdout and exit
  code as one compiled directly. The second is the property that matters:
  round-tripping only proves the *text* survives.
- **And the second property is what earned its keep.** `ret` and `ptradd` print
  no type, yet the backend read `inst.type` from both — so those modules
  round-tripped perfectly and then segfaulted the backend. `ptradd` now prints
  its pointer type (`ptradd.^i32 v1, v2`), since nothing else in the line
  carries it. `ret` instead got a *backend* fix: the returned type is already in
  the function's signature, so reading it from there removes the dependence on a
  field the text does not carry, rather than printing the same type twice.
- **Reporting order matters in a test with a guard.** The vacuous-pass guard
  ("no golden test was compared both ways") originally ran before the failure
  report, so the first regression this test caught was reported as a missing
  comparison instead of as seven broken builds. Guards go last.

**Still open for Phase 7's DoD.** Cross-module support in Stage 1's sema. The
seam itself is now proven end to end: every golden test, including the
multi-module one and the ones using aggregate returns, compiles and runs
identically through MIR text.

---

## D-0029 — Stage 1 loads its own import graph into one shared AST arena

**Date.** 2026-12-25
**Status.** Accepted
**Phase.** 7 (self-hosting port)

**Context.** Stage 1's front end stopped at the file it was handed. Everything
past the lexer — sema, lowering, and eventually a Stage 1 `anvilc` — needs the
whole program, because `use` makes names from other files visible. Stage 0 does
this in its driver: a `ModuleLoader` walks the import graph and hands sema a
vector of parsed files.

The port had to answer one structural question first. Stage 0 keeps a
`SourceManager` and one AST per file; node identity is the node's address, and
`Span` offsets are per file. Stage 1's AST is a flat arena with index identity,
which is what lets every sema side table be a plain array indexed by node id.
With several files, either node ids stay per-file (and every side table grows a
file dimension) or the arena is shared (and name windows stop being
self-describing, because offset 42 means something different in each file).

**Decision.** One arena for the whole program. `self-host/loader.anv` lexes and
parses the root file plus every transitive import into it, appending an
`ast.Unit` per file that pairs the file's `N_FILE` root with the two buffers its
windows point into — its source bytes and its lexer's decoded-text arena.

**Consequences.**

- **Node ids stay unique program-wide**, so `expr_types` and `node_syms` remain
  plain arrays. That was the point.
- **A name window is only meaningful with its unit.** The cost of the shared
  arena is that `begin`/`len` no longer identify bytes on their own; whoever
  compares two names must now say which buffer each came from. `ast.Unit` is
  that pairing, and sema and lowering are the next places to learn it.
- **The search path and the walk order are both copied from Stage 0**, not
  reinvented: importing file's directory, root file's directory, each
  `ANVIL_PATH` entry, then the stdlib beside the executable; depth-first, each
  file appended before its imports are visited. They have to match, because
  `--emit=ast` prints one block per module in that order and the differential
  test now compares *all* of it rather than the root block alone. Breaking the
  walk to breadth-first was the negative control: 5 of 28 files have graphs deep
  enough to tell the two apart, and the test named the exact line each diverged
  on.
- **Stage 1 finds the stdlib via `ANVIL_PATH`, not via its own path.** Stage 0
  derives stdlib locations from `executablePath()`; Anvil has no portable
  equivalent, so the loader uses `argv[0]`'s directory for the same two relative
  layouts and the test sets `ANVIL_PATH` for the dumper, which Stage 0 honors
  too. This is a gap to close when Stage 1 becomes a real driver.
- **A failed open is not recorded.** Stage 0 marks a module in-progress *before*
  parsing it, so a module whose file cannot be opened is later reported as a
  cyclic import. Nothing here reproduces that, because it only shows up in a
  compilation that already failed.

---

## D-0030 — Stage 1's checker goes whole-program

**Date.** 2026-12-25
**Status.** Accepted
**Phase.** 7 (self-hosting port)

**Context.** D-0029 gave Stage 1 the whole import graph in one arena. The
checker still looked at the root file alone: `use` was unimplemented, qualified
types were an error, and the differential test skipped every file with an
import — 13 of 32.

**Decision.** Follow Stage 0's structure: one top-level scope per module, `use`
binding an alias to another module's scope, and each pass running over the whole
program before the next one starts.

**Consequences.**

- **The scope stack is laid out `[builtins][module 0][module 1]…[locals]`.**
  Stage 0 keeps a `vector<Scope>` of hash maps and re-points a scope-pointer
  stack per module; Stage 1 has one flat array of symbol ids, so the collect
  pass fills one module's names at a time and each module's range is
  contiguous. A lookup walks the locals, then *this* module's range, then the
  builtins — every other module's range is skipped, and `use` is the only thing
  that hands out a unit index.
- **`use` aliases are bound with each module's own names, not in a later pass.**
  Stage 0 collects all files and then binds all `use`s; doing that here would
  append aliases past the next module's range. Binding them inside the same step
  is equivalent, because a `use` only needs the import graph, which the loader
  already built.
- **Nominal names moved into the type table's own pool.** A `Type`'s name used
  to be a window into the source, with a flag for synthesized payload names.
  With one source buffer per module that no longer identifies anything, so
  struct, choice, field and case names are all copied into the pool on
  declaration and the flag is gone. Comparing a name now always says which
  buffer each side came from.
- **"No type" and "the error type" had to stop being the same value.** Both were
  id 0, which a single-module checker never had to tell apart: a program that is
  valid has no node carrying the error type. A module alias does — Stage 0
  annotates `io` in `io.print` with the error type, and the typed-AST dump
  prints `<error>` for it against `?` for a node with nothing recorded. Id 0 is
  now `TY_NONE` and the fixed ids shift by one.
- **The test gained an accept-or-reject comparison.** The dumps can only speak
  for programs both stages accept, so a Stage 1 that accepts *more* than Stage 0
  prints exactly the same thing for every valid program. Both stages must now
  agree on the verdict for all 32 files.
  `tests/bootstrap/corpus/module_scope.anv` is the input that needs it: a
  reference to `print` without the `io.` alias. Making lookup walk every
  module's scope was the negative control, and that file was the only one to
  catch it in the "Stage 1 accepts too much" direction — the other six verdict
  failures were Stage 1 wrongly *rejecting*, from name collisions this tree
  happens to be full of (`emit`, `print_window`, `release`).

**The bug opening those files up found.** `fn(^IntList, fn(i32, i32) -> bool)`
resolved as `fn(^IntList, i32)`. Parameter type ids were appended straight to
the table's shared parameter list, and resolving a function-pointer parameter
appends a window of its own right in the middle of the outer one, so the outer
signature read the inner signature's first parameter as its second. The fix is a
scratch stack with a mark, as in D-0025's call operands — the same shape as
D-0023, and the third place a shared append-only buffer has been interleaved by
nested construction. Anywhere Stage 0 builds a `std::vector` locally and hands
it over, Stage 1 needs mark-and-take.

That it survived the sema port is the fourth time a gap in the corpus hid a real
defect: the one file in the tree with a function-pointer parameter
(`tests/golden/modules/intlist.anv`) also has an import, and the typed-AST
comparison skipped every file with an import.
`tests/bootstrap/corpus/fn_pointers.anv` is the single-module case, which fails
on its own under the negative control.

**Still open for Phase 7's DoD.** Lowering is still per module: Stage 1 lowers
the root, Stage 0 lowers every module into one MIR module.

---

## D-0031 — Stage 1 lowers the whole program into one MIR module

**Date.** 2026-12-25
**Status.** Accepted
**Phase.** 7 (self-hosting port)

**Context.** D-0029 and D-0030 gave Stage 1 a whole-program AST and checker, but
lowering walked the root module alone, so the differential test compared MIR
only for files without imports.

**Decision.** Follow Stage 0's `lowerProgram`: one MIR module, every module's
globals in load order, then every module's functions in the same order. The MIR
no longer holds a source buffer of its own; each name or literal spelling in it
is a `Text` (buffer, begin, length), and a link name is a `Link` of two of them,
the declaring module's name and the symbol's.

**Consequences.**

- **The owner comes from the symbol, not from the module being lowered.**
  `sema.Symbol` records the unit that declared it. The alternative, a
  "qualified" flag resolved against one module name at print time, is what the
  single-module version did and cannot express a call into another module.
- **Only the root's `main` is bare.** The old code left any `main` unqualified.
  An imported module's `main` is an ordinary function (D-0018).
- **A float constant is spelled in its declaring module's buffer**, not the
  using one's, because Stage 1 prints the literal's source text (D-0025).
- **Lowering re-enters the checker's module scope.** `sizeof` resolves its type
  expression again during lowering, so the checker has to be pointed at the
  module that wrote it.
- **Strings need no per-module treatment.** Interning already copies decoded
  bytes into the MIR module, so equal literals in different modules share one
  entry, as in Stage 0. Only the buffer they are read from changes per module.

**Verification.** MIR now agrees on all 30 files that type-check, against 14
import-free ones before. Eight negative controls were run: lowering the root
only, reversing module order, taking the owner from the root, leaving every
`main` bare, reading a float constant or a string from the wrong buffer,
resolving `sizeof` in the root's scope, and not interning. All fail the test.
`tests/bootstrap/corpus/cross_module.anv` is the only file that catches two of
them, the bare `main` and the misread float constant: nothing else in the tree
has a non-root `main` or uses another module's float constant.

**A latent bug found on the way.** `types.at` returns a pointer into an array
that is reallocated as types are interned. Checking a call, checking a struct
literal and lowering a struct literal each held one across a nested expression,
which can intern a type, and then read freed memory. No wrong output was
observed; the three sites were found by reading, and now copy what they need
first. The rule is the companion of mark-and-take: do not hold a pointer into a
growable table across a call that can grow it.

**Still open for Phase 7's DoD.** The Stage 1 driver (D-0038).

---

## D-0032 — Diagnostics: stable codes, `anvilc explain`, one error per mistake (2026-12-25)

**Status:** accepted. Tier 0 of the developer experience brief. Extends D-0020 and
replaces its rendering format.

- **Every error has a permanent code, and there is no API to report one without it.**
  The registry is one X-macro file (`diagnostics/codes.def`) holding the number, title,
  explanation and a wrong/right pair of programs. The `driver.explain` test compiles
  every pair, so an explanation cannot drift from the compiler. Ranges and rules are in
  DIAGNOSTICS.md, whose table is generated.
- **The rendered form is now a header, `--> file:line:col`, and a numbered snippet**,
  instead of `file:line:col: error: message`. The headline is what people read, and long
  paths used to push it off the line. Tools were never meant to parse the text: they
  have JSON, which gained `code` and `help` without a version bump, because both only
  add keys.
- **`help` is separate from `note`.** A note is a second location; a help is a fix, quoting
  the user's own source. "did you mean" stays in the headline, where D-0020 put it.
- **One mistake, one error.** The parser reports at most once per token, resumes at the
  '{' of a broken header so the body is still checked, and skips whole bodies after a
  broken declaration. `if x = 5 {` used to give an error per following statement.
- **A missing '}' is found by layout, but only once the file is known to be unbalanced.**
  Blame goes to a '{' whose '}' is indented for an outer block, and the scan stops at the
  next unindented `name :: fn`. Layout never affects a file whose braces balance, so
  unindented code stays valid.
- **Syntax from other languages is recognised where it cannot be valid Anvil**, such as
  `x++`, `let x`, `i32 x`, `*p`, `p->x`, `//`. `a --b` is valid, so `--` is only reported
  where no operand can follow. The set of accepted programs did not change: 5,000 randomly
  mutated sources got the same verdict from the compiler before and after.
- **Stage 1 is unaffected.** It counts errors without formatting them, and no token, AST,
  type or MIR dump changed.

---

## D-0033 — The `anvil` command, one format, `anvil.toml` (2026-12-25)

**Status:** accepted. Tier 1 of the developer experience brief.

- **`anvil` is a second executable, not new modes of `anvilc`.** The compiler stays a
  plain source-to-output program, which is what Phase 8 has to replace. `anvil` links the
  same lexer and parser for formatting and finding tests, and runs `anvilc` to compile.
- **The formatter has no settings and keeps the author's line breaks.** It decides
  indentation, spacing, blank lines and comment alignment. Newlines are syntax in Anvil,
  so a formatter that joined or split lines would be choosing statements.
- **The formatter may not change a program.** It works on tokens, lexes its own output, and
  refuses to write unless tokens and comments are the same ones (E0604).
- **Continuation lines get one extra indent, never alignment under a bracket.** Alignment
  breaks when a name changes length. This is visibly different from how `self-host/` is
  written; that code is left alone until its port settles.
- **A test is a function named `test_*` with no parameters and no result.** No new syntax.
  Each runs in its own process, because a language with raw pointers needs a crash to
  fail one test rather than all of them.
- **`anvil.toml` holds a name, an entry file and dependencies by path.** Dependencies reach
  the compiler as extra module roots through `ANVIL_PATH`, so `anvilc` knows nothing of
  packages. Two packages that both define a module of the same name are not told apart.
- **`anvil watch` polls modification times** four times a second. It needs no code per
  platform and an Anvil project has few files.

---

## D-0034 — `anvil-lsp` replaces the TypeScript server (2026-12-25)

**Status:** accepted. Tier 2 of the developer experience brief. Completes D-0016.

- **The language server is a C++ program linked against the front end.** The TypeScript
  server guessed symbols and completions with regular expressions, which is a second front
  end. It is gone; the extension only starts `anvil-lsp`.
- **`ModuleLoader` moved out of the driver into `anvil_loader`,** so the compiler and its
  tools agree on which file a module name means. An overlay supplies unsaved buffers.
- **Every open file is analyzed as the root of its own program**, from scratch, on each
  change. The largest file in the repository takes about 20 ms, so incremental analysis
  would buy nothing yet.
- **After a syntax error the rest is still type-checked, but silently.** Hover and
  completion keep working while a line is half typed, and the errors shown stay exactly
  those of `anvilc --check`. Sema therefore has to survive any tree the parser returns.
- **Completion parses the file with a placeholder at the cursor**, so member completion
  comes from the type checker and not from pattern matching.
- **An error in an imported file is shown on the `use` that brings it in**, with a link.
- **The server is found, not configured**: the workspace's build directory, then `PATH`.

---

## D-0035 — Debug builds: checks as MIR, panics in Anvil, DWARF (2026-12-25)

**Status:** accepted. Tier 3 of the developer experience brief.

- **The language still has no runtime checks; debug builds do.** An index out of bounds
  stays undefined behaviour, and `--checks` uses that freedom to stop with a message.
  `anvil run`, `test` and `build` use it by default, and `--release` does not.
- **A check is ordinary MIR** that branches to a function in `std.panic`, which is written
  in Anvil. No backend, present or future, has to know about checks. Without the flag the
  MIR is byte for byte what it was, so Stage 1 has nothing to follow.
- **Traces come from a chain of frames that checked functions maintain**, not from
  unwinding. It needs no debug info, symbolizer or platform code, and survives
  optimization. The price is some stores per statement: the self-hosted front end takes
  about 1.5 times as long. The chain is one global, so code called from several threads
  prints unreliable traces.
- **`&a[a.len]` passes the check**, because an end pointer is valid.
- **Running out of stack is not reported by the program itself.** Its signal handler would
  need a second stack, which plain `signal` cannot provide. `anvil run` explains the
  crash instead.
- **Debug info says the language is C.** gdb and lldb do not know Anvil, and C's types and
  expressions are right for nearly everything. A choice is a struct of its case and a union
  of its payloads.

---

## D-0036 — The REPL compiles whole programs and generates only what is new (2026-12-25)

**Status:** accepted. Tier 3 of the developer experience brief.

- **An entry becomes a complete module**: the session's declarations plus a function around
  the entry, through the normal loader, parser, sema and lowering. There is no second
  notion of what Anvil means. Functions and globals the JIT already has are turned into
  extern declarations before code generation.
- **`backend::JitSession` is the only new backend interface**, with ORC behind it.
- **Replacing a declaration recompiles every function of the session**, so callers see the
  new one. Replacing a type drops the variables that contain it, since their memory has
  the old layout, and says so.
- **Entries run with checks, in the same process.** A panic, a crash or Ctrl-C jumps back
  to the prompt. Anvil has no destructors, so nothing is skipped by the jump.
- **It is a separate executable** because it contains the LLVM backend; `anvil` stays
  small.

---

## D-0037 — Documentation comments and pages (2026-12-25)

**Status:** accepted. Tier 4 of the developer experience brief.

- **A doc comment is the run of `#` lines directly above a declaration.** A marker such as
  `##` would add a rule to learn and leave every existing comment undocumented. The
  lexer still drops comments; the tools read them from the source by position, so the
  language, its token stream and its AST are unchanged.
- **The markup is backquotes, lists and indented code.** That is what comments already
  look like, and it reads well unrendered.
- **`anvil doc` writes one self-contained page** with the project, its dependencies and
  the standard library. It opens from disk, needs no server, and one search covers all.
- **Declarations without a comment are listed, but folded away.** Anvil has no private
  names, so being documented is what marks a name as meant for others.
- **The stdlib page is generated, not committed.** The guide's tables stay as an overview.
- **Documents show real output.** A `text output` block after an example is compared with
  what the example prints when run.

---

## D-0039 — Packages are Git repositories, pinned in the manifest (2026-12-25)

**Status:** accepted. Tier 5 of the developer experience brief. D-0038 belongs to the
Stage 1 lowering work.

- **`{ git = "...", rev = "..." }` next to `{ path = "..." }`.** No registry and no
  resolver. Those can come when there are packages to fill them, and nothing here is in
  their way.
- **`rev` is a tag or a commit; branches are refused.** The manifest then pins the build
  by itself and no lock file is needed. A tag that its owner moves goes unnoticed by those
  who already fetched it, which the documentation says.
- **One revision of each package in a program.** Imports have no version in them, so two
  copies could not be told apart. A conflict is an error that names both.
- **Commands fetch what is missing; the editor never does.** Opening a file should not
  start a download.
- **Packages are kept in the project's `build/packages/`**, not in a shared cache. It is
  simpler, and deleting `build/` always gives a clean start.

---

## D-0040 — The playground compiles on the server and runs in the browser (2026-12-25)

**Status:** accepted. Tier 5 of the developer experience brief.

- **Programs run as wasm in the visitor's browser.** Running strangers' native code on a
  server needs a sandbox that has to be right. This way the browser is the sandbox, and
  the server only runs the compiler, under limits on time, memory and size.
- **The compiler itself is not built to wasm.** That would mean shipping LLVM to the
  page. The self-hosted compiler may make it practical later.
- **`--checks` now works for wasm targets**, so the playground shows located panics. The
  C functions that `std.panic` uses are imports, like any other `extern` (D-0019).
- **The examples are the tour's programs**, read from the document, and a shared link
  contains the program. The server stores nothing.

---

## D-0038 — the Stage 1 driver: a separate process for code generation

**Context.** Phase 7's Definition of Done is "a Stage 1 `anvilc`, written
substantially in Anvil, [that] builds via Stage 0 and passes the full existing
test suite". The front end was ported, but only as a dumper that counted errors.

**Decision.** `self-host/main.anv` is a compiler driver with Stage 0's command
line and exit codes. It writes MIR text to a temporary file and runs Stage 0's
binary with `--from-mir` for object emission and linking. The build puts it at
`build/compiler/anvilc1`, beside the `anvilc` it looks for; `ANVIL_BACKEND` names
another one.

**Consequences.**

- **Diagnostics are printed once, by one process.** If the front end failed, by
  Stage 1; otherwise by the code generator, which gets `--diagnostics=` passed on.
- **The code generator never sees source.** `bootstrap.stage1_driver` replaces it
  with a stub to check that, so the suite cannot pass by falling back to Stage 0's
  front end. An environment variable stops a Stage 1 that is mistakenly named as
  its own code generator from running itself forever.
- **OS differences are chosen by module path.** Anvil has no conditional
  compilation, so `platform/windows/` and `platform/posix/` each hold a `platform`
  module, and the build puts one of the directories on `ANVIL_PATH`. Only the
  Windows one has been run.
- **All diagnostic text is in `self-host/messages.anv`,** so a change to Stage 0's
  wording has one place to be repeated, and `bootstrap.diagnostics` fails until it
  is.
- **Checks run in Stage 0's pass order,** each pass over the whole program before
  the next, because the order errors are reported in is part of the output.

**Verification.** The external suite passes against both compilers. Two sabotaged
Stage 1 builds, one with a reworded message and one without the return-path check,
both fail `bootstrap.diagnostics`. "did you mean" can still differ from Stage 0
when two candidates are equally close, since Stage 0 takes them in hash-map order.

**Found in Stage 0, not fixed here.** `--emit=mir` prints floats with six digits,
so `1.23456789` read back through `--from-mir` is a different number; Stage 1
prints the literal itself (fixed by D-0045). A constant that uses a later constant folds it as 0.
Named constants are rejected as array sizes in struct fields and signatures.
Stage 1 reproduces the last two. (Those two were fixed in both stages by D-0041.)

## D-0041 — constants are evaluated when first needed

**Context.** Constants were folded in one pass, in declaration order, and a name
not folded yet read as 0. `B :: A + 1` before `A :: 5` silently gave 1. Struct
fields and signatures are resolved before that pass, so there *every* named array
size was 0 and rejected as "must be positive".

**Decision.** Folding a name evaluates that constant first, in the module that
declares it, and remembers the result. Order stops mattering, for constants,
globals and array sizes alike. The alternative, requiring definition before use,
would make constants the only top-level names with an order. Folding also accepts
`module.NAME`, which was rejected before.

**Consequences.**

- **A constant reached again while it is being evaluated is a cycle:** "constant
  'A' is defined in terms of itself", at its name. It is reported once.
- **A constant that failed has no value,** so an expression using it is not
  reported again. Before, it counted as 0, which could cause a second, misleading
  error.
- **An error in a constant can be reported earlier than its place in the file,**
  when a type needs it. Both stages do this in the same order.

**Verification.** `golden.const_order` and `golden.bad_const_cycle` fail with the
compilers from before the change and pass after it, in both stages.

---

## D-0042 — Stage 1 follows D-0032, and `explain` stays with Stage 0

**Context.** D-0032 gave every error a code, a new layout, help lines and a parser
that reports one mistake once. It called Stage 1 unaffected, because Stage 1 only
counted errors then. By the time the two met, Stage 1 printed Stage 0's messages
word for word (D-0038), so it had to follow.

**Decision.** Stage 1 prints what Stage 0 prints, in text and JSON, including the
parser's recovery. Two choices were open:

- **A message's id contains its code.** In `self-host/messages.anv` an error's id
  is its code times 100 plus a number. The code is therefore part of adding a
  message, as it is in Stage 0, where the reporting function requires one.
- **`anvilc1 explain` is answered by the code generator,** as `--version` and
  `--print-targets` are. The explanations are a thousand lines of prose that no
  phase of the front end reads. A second copy could only fall out of step, and
  the binary holding the first is needed for every build anyway. Without a code
  generator `explain` fails with E0603, which says how to provide one.

**Consequences.**

- Changing a message, code or help line in Stage 0 needs the same change in
  `self-host/`, and `bootstrap.diagnostics` fails until it is made.
- A name declared again as another kind of thing gets a symbol of its own, as in
  Stage 0, so the first declaration is checked against itself. The case
  `redeclared_kinds` failed before Stage 1 did this.
- **`-g` and `--checks` (D-0035) are refused by Stage 1,** though its usage text
  lists them. Debug info needs positions that MIR text does not carry, and the
  checks are inserted by Stage 0's lowering. A build that quietly lacked either
  would be worse than an error.
- The three errors only Stage 1 has - no code generator, one that does not start,
  no temporary file - are E0603, "code generation failed".

**Verification.** `bootstrap.diagnostics` compares 72 cases, which reach every
message and help line, and 400 random mutants. Three deliberately broken Stage 1
builds each fail it: one wrong code, a wrong margin, and reporting twice at one
token. `bootstrap.stage1_driver` runs `explain_test.py` against Stage 1, so every
example program gives its code there too.

---

## D-0043 — Phase 8: a self-built compiler must be the same bytes

**Context.** The charter asks for a scripted Stage 0 → 1 → 2 build in which Stages 1
and 2 behave identically over the test suite, with identical object code as a stretch
goal. Behaviour alone is a weak test: it says nothing about code the suite does not
reach.

**Decision.** `tests/bootstrap/bootstrap_test.py` requires identical MIR from Stages 0
to 3, and identical objects and executables from Stages 1 to 3, at `-O0` and `-O2`. The
stretch goal held on the first attempt, so it is a requirement and not a report.

- **One thing is excused:** `TimeDateStamp`, four bytes in the COFF header of a Windows
  executable, where the linker writes the time. An ELF build ID needs no exception,
  because it is a hash of the contents.
- **Each stage writes its MIR with no code generator available,** so no other compiler
  can have done its work, and generating code from that text by hand gives the object
  that the normal build gave.
- **Behaviour is compared between unlike binaries,** Stage 1 at `-O2` and Stage 2 at
  `-O0`. Two builds at one level are the same bytes and could not disagree.
- **The suite runs on Stage 2 as well,** as `stage2.*`. It adds little to identical
  bytes, but it is what the charter asks for, and it tests the binary directly.

**What this does not show.**

- **Nothing about the backend.** Every stage hands its MIR to the same C++ backend, so
  a code generation bug would be the same in all of them.
- **Nothing about a mistake that both front ends make.** Stages 1 to 3 agree with each
  other by construction once Stage 1 is right; what tests Stage 1 is that Stage 0,
  written separately, gives the same MIR.
- `-g` and `--checks` are not covered, because Stage 1 refuses them (D-0042).

**Consequences.** `unit_tests`, `golden_debug.*`, `driver.debug`, `tool.*`, `layering`
and `bootstrap.mir_roundtrip` do not run on Stage 2: they test Stage 0's C++ code, its
debug builds or its MIR reader. `bootstrap.stage1_diff` does not either, because check 5
of the script compares the same dumps between Stages 1 and 2 more strictly.

**Verification.** The script's own controls fail the comparison with a compiler that
compiles `-` as `+`, a Stage 2 with one instruction changed, an executable with one byte
changed, and Stage 0 in the place of a later stage. Run on a source tree with that `-`
fault, the whole script fails, because the resulting Stage 2 crashes.

**Not decided here.** The charter's next step is to freeze Stage 0 to bug fixes and
develop the language in `self-host/`. That is the owner's to take.

---

## D-0044 — `-g` and `--checks` in Stage 1: positions in MIR text

**Context.** Stage 1 refused both flags (D-0042), so it could not replace Stage 0 for
the debug builds that `anvil run` and `anvil test` make. The checks are ordinary MIR
(D-0035), which any front end can write. Debug info was the harder half: the backend
makes it from source positions, and MIR text had none.

**Decision.** With `-g`, MIR text says where everything came from.
`compiler/include/anvil/mir/print.hpp` describes the form.

- **Without `-g` the text is byte for byte what it was.** Positions stand behind ` !` at
  the end of a line, and sources have lines of their own, so the text with positions is
  the text without them plus something that can be removed again. Tests require this.
- **A source file is given as its path and the length of each line, not its contents.**
  Positions are byte offsets, and this is the least that turns one into a line and a
  column. The reader makes a file of blanks with those lines, so the backend needs no
  second way to look positions up. The code generator still sees no Anvil source.
- **Names that only debug info uses,** those of fields, are in the position part of a
  type's line. The type itself still names none (D-0026).
- **`--from-mir -g` on text without positions gives a program without debug info.** It is
  no error, since the text may come from anywhere. `--from-mir --checks` stays one: checks
  cannot be added to MIR.
- **Stage 1 adds the checks itself,** in `lower.anv`, instruction for instruction as
  Stage 0 does. Having the reader insert them would have needed types and positions of
  expressions that MIR no longer has.

**Bugs found on the way.**

- Two modules that each declare a type of the same name did not get through MIR text,
  which has one namespace for types. Stage 1 could not compile such a program. The second
  type is now written `Name'2`; `--checks` would have made this common, because it adds a
  type called `Frame`.
- `--emit=types` of Stage 0 showed the wrong one of two such types.
- Stage 1 did not find `use std . io`, which Stage 0 reads as `std.io`.
- The order of two instructions at the end of a checked function was up to the C++
  compiler that built Stage 0, so Stage 0 built elsewhere could give other MIR.

**Consequences.**

- Nothing in `anvilc`'s options needs Stage 0's front end any more. Whether to freeze it
  (D-0043) is still the owner's decision.
- Where a position points is part of what the two front ends must agree on. Changing the
  span of an instruction in `lower.cpp` needs the same change in `lower.anv`, and
  `bootstrap.flags` fails until it is made.
- The self-build is also done with `--checks`, which makes every stage a checked program:
  no index, pointer or divisor in the compiler is wrong while it compiles itself.
- With `-g` a Windows executable names its `.pdb` file by an ID and a path. The comparison
  of executables excuses that record and the link time, and nothing else.

**Verification.** `bootstrap.flags` compares the MIR and the LLVM IR of every source with
each flag and with both, object files for Linux, Windows, macOS and wasm32, and the output
of twenty failing checks. It fails with each of six broken Stage 1s: a bound off by one, a
trace off by a line, a missing null check, a wrong position, a wrong scope, a wrong field
name. Stage 0's debug info is what `driver.debug` tries in gdb or lldb; on the Windows PC
where this was made neither works, so stepping through a program there is untested.

---

## D-0045 — float constants in MIR text are exact

**Context.** Stage 0 printed them with `%g`, six digits, so `--emit=mir` followed by
`--from-mir` turned `3.141592653589793` into `3.14159`. D-0026 made the text a
serialization, which has to give the value back. Ordinary builds never go through the
text. Stage 1 prints the literal's source spelling and was already exact.

**Decision.** Stage 0 prints the fewest digits, from six to 17, that read back as the
same `double`. A constant that six digits describe prints as before, `2` or `1e+06`.
Always printing 17 would be simpler, but `0.1` would read `0.10000000000000001`.

**Consequences.** `bootstrap.stage1_diff` still compares floats as numbers, because the
spellings differ, but no longer fails on a literal with more than six digits.
`golden/float_precision.anv` puts such constants through that test and
`bootstrap.mir_roundtrip`. `--emit=ast` still prints `%g`: nothing reads it back.

---

## D-0046 — The tools ask `anvilc1`

**Context.** `anvil`, `anvil-lsp` and `anvil-repl` were linked against the C++ front
end. As long as they are, every change to the language has to be made twice, and Stage 0
cannot be frozen. They could be rewritten in Anvil, or go on as C++ programs that get
what they know about Anvil from Stage 1.

**Decision.** The second. Most of their code is processes, Git, JSON-RPC, HTML and the
JIT, none of which is about the language. What is about the language is now
`anvilc1 query <kind> <file>`, which prints one JSON object. `self-host/query.anv`
describes the questions: `outline`, `format`, `index`, `names`, `statements`, `mir`.

- **A question is a process.** The largest files here take under 20 ms, so a server that
  stays up would gain little, and a compiler that crashes on half-typed code costs the
  editor one answer and not the session.
- **Answers are about names and places, not syntax trees.** A tool that walked the tree
  would have to know what it means, which is the second front end again.
- **The formatter is part of the compiler now,** in `self-host/format.anv`. It works on
  tokens and needs nothing that a tool has.
- **`--overlay <path> <contents>` stands in for a file,** for unsaved buffers and for the
  REPL's entries. Contents go through files because a command line is too short. The
  language server passes only files that differ from what is on disk.
- **There is an answer for any input,** with exit code 0. After a syntax error the rest is
  still checked, silently, as in D-0034.
- **The REPL reads MIR as text** and gives it to the JIT, as `--from-mir` does. Its session
  works as in D-0036.
- **`query` is not in the usage text,** and its answers may change with any version. It is
  between programs that are built and shipped together.

**What stays in C++.** The three programs, the backend, and the reader of MIR text.
`layering` fails when a file under `tools/` includes the C++ lexer, parser, sema, loader
or lowering. The playground still runs `anvilc`; it uses nothing that is Stage 0's alone.

**Consequences.** The tools need `anvilc1` next to them, and `ANVILC` now has to name a
Stage 1 compiler. `anvil fmt` is slower by about 2 ms for a file and the REPL by about
10 ms for an entry, measured on Linux. The loader's overlay and the C++ formatter are gone.

**Verification.** `tool.query` tests the answers, and asks all six questions about 300
damaged sources. The existing tests of the three tools pass unchanged. Before the C++
versions were removed, old and new were compared directly: the formatter on 9,500 files,
most of them damaged, without a difference; the language server on 2,200 files and
400,000 questions, where the only differences were in damaged files, and in most of them
the new one knew more; the reference page, byte for byte; and a REPL session of 100
entries, the same but for addresses.

---

## D-0047 — Tests on GitHub; macOS (2026-12-26)

**Context.** The charter promises Linux, macOS and Windows. The suite was run by hand, on
Windows and Linux, and nothing had ever run on macOS.

**Decision.** `.github/workflows/tests.yml` builds and runs the whole suite on all three for
every pull request and every push to `main`. macOS means ARM64: LLVM publishes no 22.1.5
for Intel Macs.

- **`tools/fetch_llvm.py` gets LLVM,** on GitHub and for anyone building Anvil. It checks the
  release archive against a checksum in the script and keeps a tenth of it.
- **A missing program fails the run.** CMake leaves tests out when there is no Node or
  `wasm-ld`, which is right on someone's machine and wrong here.
- **On macOS Anvil is linked with LLVM's linker.** The release's libraries are LLVM bitcode,
  and Apple's linker reads only that of its own, older LLVM. Programs that Anvil compiles
  still go through the system's linker (D-0015).
- **macOS has its own Stage 1 OS layer,** `self-host/platform/macos/`, because a program
  finds its own path differently there and Anvil has no conditional compilation (D-0038).

**What macOS turned up.**

- Neither compiler found the standard library or the other one: both read `/proc`.
- `--emit=types` printed `?` for a loop variable. It looked the statement up by the address
  of the `std::variant` around it, which is the same address only in some C++ libraries.
- The REPL named a missing function with the `_` that macOS puts in front of symbols.
- The playground could not compile: macOS refuses the limit on memory, so it has none there.
- With `-g`, an executable records the path and time of its object file, which D-0043's
  comparison of executables now leaves out.

**Not covered.** Intel Macs, Linux on ARM64 (covered since D-0049), and debuggers on Windows, where gdb cannot
read the debug info and the lldb on GitHub's machines does not start.

---

## D-0048 — The website is made from the repository's Markdown (2026-12-26)

**Context.** The documentation is good to read on GitHub once you know which file you want.
A newcomer does not, and nobody can search it or link to an error code.

**Decision.** `www/` holds a static site built with **Astro Starlight** (0.43, on Astro 7).
It is maintained, takes our TextMate grammar as it is, has search that works offline, and
needs no JavaScript for reading. mdBook would need a second definition of the highlighting,
Docusaurus and VitePress bring a JavaScript framework to pages that are only text, and
Material for MkDocs is in maintenance mode.

- **Documents stay plain Markdown in `docs/` and the root.** `www/content-map.yaml` says
  which becomes which page. A script adds what the site needs, splits long documents, and
  turns links between files into links between pages. Its output is not committed. Only the
  pages that make no sense on GitHub, such as the landing page, live in `www/content/`.
- **Error pages come from `codes.def`** and the library's reference from the page that
  `anvil doc --std` writes, so both say what the tools say.
- **Run buttons need no server.** Every complete example is compiled to WebAssembly when
  the site is built, run once to check its output, and runs in the reader's browser with the
  playground's runtime. Changing a program takes a compiler; D-0053 brings one.
- **Every `anvil` block in the documents is checked** by `docs.*_examples`, for all three
  compilers. Fragments, which were skipped before, have to parse. A block that shows a
  mistake names its error with `should_fail=`, and one that cannot be checked says `sketch`.
- **GitHub Pages** hosts it. The `Website` workflow builds the compiler from source, as
  there are no released binaries to fetch.

**Not yet.** One version is documented, the one on `main`. There is a single release, and
[the versioning policy](docs/VERSIONING.md) allows changes at every 0.x, so a version switch
is due with 0.2: build the tag with `SITE_URL` ending in `/0.1`. The compiler does not print
the address of an error's page either, since the address should be final first.

---

## D-0051 — Names are private unless marked `pub` (2026-12-26)

**Status:** accepted; Divine chose it. Supersedes "everything is exported" in D-0018.

- **Private is the default.** A forgotten `pub` is noticed by whoever needs the name, and
  adding it breaks nobody. A forgotten `private` turns an accident into something others
  rely on. The default cannot change after 1.0, and 0.1.0 had no downloads yet.
- **`pub` is not a keyword.** A top-level declaration cannot start with two names, so the
  parser tells it from a name by what follows. Programs that use `pub` as a name keep
  working, and the token stream is unchanged.
- **The AST dump wraps a public declaration in `(pub ...)`,** so `bootstrap.stage1_diff`
  compares it. MIR does not mention visibility: both link names and code are the same.
- **It is checked where a name is looked up in another module, and nowhere else.** Public
  declarations may mention private types. A rule against that would need a second pass, and
  would forbid handles that callers hold without knowing what is inside.
- **A private name costs one error.** The checker goes on as if it were public.
- **Fields follow their type.** Hiding single fields can be added without breaking anything.
- **`anvil test` calls private `test_` functions** through `anvilc1 --insider=<module>`,
  which lets the one module it generates use private names. Like `query`, it is between
  programs that are shipped together and not in the usage text.
- **A module's imports are not its members.** Both checkers found them there by accident,
  without an error, and code generation then failed.
- **Both compilers have it.** Stage 0 builds `self-host/` and `stdlib/`, so neither could
  use `pub` until Stage 0 knew it. It is meant to be Stage 0's last language feature.

**Verification.** `golden.visibility` for what is allowed, on all three compilers;
`private_names`, `pub_syntax` and `pub_missing_brace` in `diagnostics_cases.txt` for what is
not. The marks in `self-host/` and `tests/` were set where the compiler asked for them;
tables of constants are public as a whole.

---

## D-0049 — Releases come with programs to download (2026-12-26)

**Context.** Installing Anvil meant fetching 2 GB of LLVM and building it.

**Decision.** `.github/workflows/release.yml` builds `anvil`, `anvilc`, `anvilc1`,
`anvil-lsp` and `anvil-repl` for x86-64 and ARM64 Linux, ARM64 macOS and x86-64 Windows when
a version tag is pushed, and attaches them to the release.

- **One flat directory, programs beside `stdlib/`.** That is the installed layout both
  compilers already look for, so nothing in them changed.
- **File names have no version,** so that `releases/latest/download/...` always works.
- **Nothing to install but a C toolchain.** zstd, and on Linux zlib and the C++ library, are
  linked in. `package.py` fails if a program loads any library that the system does not have.
  The C toolchain stays necessary for linking (D-0015).
- **Linux is built on Ubuntu 22.04,** in a container. The programs run on glibc 2.35 and
  newer.
- **macOS has to be 26 or newer.** The lexer reads floats with `std::from_chars`, which older
  versions of Apple's C++ library do not have.
- **Each download is tried before it is attached,** on a machine that did not build it: the
  tests of the tools run against the unpacked files. Linux uses Debian 12 there.
- **Nothing is signed.** macOS blocks unsigned programs that a browser downloaded, but not
  those from `curl`, so the instructions use `curl`. Signing takes a paid Apple account.
- **The tests also run on ARM64 Linux now.** D-0047 left it out.

---

## D-0050 — Stage 1 has tests of its own (2026-12-26)

**Context.** `unit_tests` links Stage 0's C++ code. What was known about Stage 1's front end
beyond the golden programs was that it agrees with Stage 0, which stops meaning anything
once Stage 0 is frozen and the language moves on.

**Decision.** `tests/stage1/` states what Stage 1 does, in two ways that do not run Stage 0's
front end.

- **Unit tests in Anvil** (`stage1.unit.*`), with `std.testing` and `anvil test`. They import
  the compiler's modules and call them, and Stage 1 builds them. They cover what the C++
  unit tests do, except for reading MIR text and `anvil.toml`, which stay in C++. An error is
  compared whole, with its place, notes and help, where the C++ tests mostly look at the
  message.
- **Recorded output** (`stage1.recorded`, `stage2.recorded`): the tokens, trees, types and MIR
  of `tests/bootstrap/corpus/` and `tests/golden/`, and the text of every error in
  `diagnostics_cases.txt`. An intended change is recorded with `--update`, and is then there
  to read in the commit.

**Consequences.**

- The recorded output is right because Stage 0 gives the same today: `bootstrap.stage1_diff`,
  `bootstrap.diagnostics` and `bootstrap.flags` pass at this commit. They stay until Stage 0
  is frozen. After that, the review of a changed recording takes their place.
- The standard library's part of the MIR and of the trees is left out, so that a change to the
  library does not change every recording.
- A new message needs a case in `diagnostics_cases.txt` here too.
- `anvil test` builds with `--checks`, which found that `diag.line_at` indexed an empty `str`
  while measuring a line. The byte was there, so an ordinary build was right, but a compiler
  built with `--checks` stopped with a panic instead of printing its first error.

**Not covered.** Code generation, which is the C++ backend's. The random mutations of
`bootstrap.diagnostics` have no recording; `stage2.diagnostics` still runs them on Stage 1
and Stage 2, which finds a crash but not a wrong message.

---

## D-0053 — The website's playground compiles in the browser (2026-12-26)

**Context.** The site is static files, and D-0040's playground needs a server that compiles
strangers' programs: something to pay for, keep up and protect. That decision left the
compiler out of the browser because of LLVM, and expected the self-hosted one to change this.

**Decision.** `anvilc1` is compiled to WebAssembly (0.4 MB, 0.1 MB compressed) and gives MIR.
`playground/codegen.js` turns MIR into a WebAssembly module, in place of LLVM. Both run in
the visitor's browser; nothing is sent anywhere.

- **A second code generator** is the price. It is small because MIR is, and because the
  browser optimises what it gets. `tool.browser_compiler` requires that programs do the same
  as LLVM's, and that `anvilc1` compiled by it still gives the same MIR.
- **`self-host/platform/browser`** is a fourth system for `anvilc1`: no processes, and files
  that the page supplies.
- **`server.py` stays** for working offline and with the real code generator. Both use the
  same editor, `play.js`. `PLAYGROUND_URL` is gone: examples link to the site's own page.

**Not covered.** Programs of several files, input, and anything but wasm32.

---

## D-0052 — Stage 0 is frozen, and the compiler is built from its own MIR (2026-12-26)

**Status:** accepted; Divine chose the form of the snapshot.

**Context.** The charter (§7) freezes the C++ compiler once Stages 1 and 2 agree, and has the
Anvil one built "from the last known-good snapshot". There was none: every build compiled
`self-host/` with Stage 0, so the compiler and the standard library could only use what
Stage 0 knew, and every feature had to be written twice.

**Decision.** `self-host/snapshot/` holds the compiler as MIR text, one file for each OS layer.
A build runs `anvilc --from-mir` on the file for its system and compiles `self-host/` with the
result. Stage 0's front end - lexer, parser, sema, loader, lowering - gets bug fixes only.
The backend, the reader of MIR text, the driver and the tools are used by every build and
are not frozen.

- **MIR text rather than programs.** It needs no download and no trust: anyone can make it
  again and compare. It is also the same whatever `--target` says, so one machine makes the
  files for every system, and a new system needs no compiler to exist there first. Released
  programs would have needed one build for each. Keeping Stage 0 as the builder would have
  meant that `self-host/` and `stdlib/` never use a new feature.
- **A snapshot is replaced when `self-host/` or `stdlib/` wants a feature it does not know,**
  and not otherwise. First the feature is added without being used, then
  `tools/snapshot.py update`, then it may be used.
- **A snapshot is what the one before it makes of the source it is committed with.**
  `bootstrap.snapshot` makes it again and compares, for the last change and for every change
  in a merge, so an edited file fails. The first was made by Stage 0, which ties the chain
  to a compiler written separately.
- **MIR text may only change in ways that leave the current snapshot readable,** and the one
  before it, which the check still reads. An old form can go two snapshots later.

**What this does to the tests.**

- `bootstrap.stages` starts from the snapshot. Stage 1 may now differ from Stage 2 as an
  object, when the source lowers something differently than the snapshot does; Stages 2 and 3
  may not, and all three give the same MIR.
- **The comparisons with Stage 0 stay for the language both have.** A source with a line
  `# after-freeze` is left out of them, with whatever uses it, and `golden.*` does not run it
  on Stage 0. In `diagnostics_cases.txt` a name starting with `after_freeze_` does the same.
- Marking a file in `stdlib/` leaves out nearly every program, and Stage 0 can then no longer
  compile the tests that use it. Whether Stage 0's front end is still worth keeping is to be
  decided then. Until then it is a second opinion on most of the language for free.

**Consequences.**

- `anvilc program.anv` accepts the language as of `pub` (D-0051) for good. The `anvil`
  command, the editor and the REPL already use `anvilc1`; the playground now does too.
- The three files are 6 MB of text and about 0.4 MB in Git. Replacing them should add about
  0.1 MB, measured on three earlier versions of the compiler.
- `bootstrap.snapshot` needs Git history, so the workflow fetches all of it.

**Verification.** `anvilc1` built from the snapshot is the same bytes as the one Stage 0 built.
The check was tried on a snapshot with one instruction changed, uncommitted, committed, and
hidden by a proper update after it, and rejects all three. A trial feature, another word for
`while`, went through all the steps in a scratch copy: using it before the update fails,
and after it the compiler uses it in its own source and the suite passes.
