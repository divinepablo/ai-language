# Anvil — Architecture

Living document: how the system fits together and what state it is actually in.
Companion documents: [DECISIONS.md](DECISIONS.md) (why), [LANGUAGE_REFERENCE.md](LANGUAGE_REFERENCE.md)
(what the language is), [docs/PROJECT_BRIEF.md](docs/PROJECT_BRIEF.md) (the standing charter).

## Current state

**Phase 8: the compiler compiles itself, and the result is the same compiler
(D-0043).** The snapshot, an earlier version of the compiler, builds `self-host/` into
Stage 1, Stage 1 builds it into Stage 2, and Stage 2 into Stage 3. Stages 1 to 3 give the
same MIR for the compiler, and Stages 2 and 3 are the same bytes, at `-O0`, at
`-O2`, with `--checks` and with `-g`, apart from what the linker records about itself
in a Windows executable. `bootstrap.stages` checks this, and the
suite runs a third time against Stage 2 as `stage2.<name>`. Code generation is not
self-hosted: every stage uses Stage 0's C++ backend through `--from-mir`.

**Stage 0's front end is frozen (D-0052).** The language is developed in `self-host/`, which is
built from `self-host/snapshot/`: the compiler as MIR text, which `anvilc --from-mir` turns
into a program. The C++ lexer, parser, sema, loader and lowering get bug fixes only and
know the language up to `pub` (D-0051). The backend, the MIR reader, the driver and the tools are C++
that every build uses, and go on as before. [self-host/snapshot/README.md](self-host/snapshot/README.md)
says how a new feature reaches the compiler's own source.

**Phase 7: the Stage 1 `anvilc` exists.** `anvilc1` is a compiler whose whole
front end is Anvil (`self-host/`), built from its snapshot as part of the normal build
and taking the same command line (D-0038). It loads, parses, checks and lowers a
program itself, writes the result as MIR text to a temporary file, and runs
`anvilc --from-mir` on it for code generation and linking; Stage 0's front end is
never involved. Every suite that drives a compiler from outside - the golden
tests, `driver.check_json`, `docs.guide_examples` and `cross.*` - runs a second
time against it as `stage1.<name>`, with the same expectations. `unit_tests` does
not: it links Stage 0's C++ internals, so it says nothing about Stage 1, which has
unit tests of its own in `tests/stage1/`, written in Anvil (D-0050).

Stage 1 now also **reports errors as Stage 0 does**: same words, same places,
same codes, notes, help and suggestions, in text and JSON (D-0032, D-0042).
`bootstrap.diagnostics` compares the complete output over a case file that reaches
every front-end message and over 400 randomly damaged programs. Getting there added a dozen checks Stage 1
was silently missing, such as a missing `return` and a struct containing itself.

Stage 1 also has **`-g` and `--checks`** (D-0044). It inserts the checks while
lowering, as Stage 0 does, and with `-g` the MIR text says where everything came
from. `bootstrap.flags` requires the same MIR, the same LLVM IR with its debug info,
and the same panics as Stage 0's. No option of `anvilc` is Stage 0's alone now.

What follows is how the port got here, stage by stage. The **Stage 1 lexer**:
`self-host/{token,lexer,main}.anv` is the Anvil lexer plus a token dumper,
compiled by Stage 0. `bootstrap.stage1_diff` requires its token stream to be
byte-identical to `anvilc --emit=tokens` on every `.anv` file in the tree —
including the Anvil lexer's own 684-line source, which it lexes correctly
(D-0022). It recognizes every token kind and recovers from malformed input as
Stage 0 does.

The port now reaches **MIR**: `self-host/{mir,lower}.anv` lowers the typed AST
to the same three-address form Stage 0 produces, and the differential test
requires the two to print identically — instruction for instruction, including
block numbering after unreachable blocks are pruned (D-0025). Float constants
are the one normalization: Stage 0 prints the shortest exact form and Stage 1 the literal's source
spelling, so the test compares those two numerically rather than eliding the
value. Lowering the MIR slice also exposed two bugs in the earlier slices that
their own dumps could not see — globals folded to `0`, and missing payload
struct types for `fieldaddr`.

The MIR text form is now a **complete serialization** rather than a debugging
dump (with `-g` it carries source positions too, D-0044; `print.hpp` describes the
form): a `type` section in the module header declares each nominal type's layout,
which the instruction stream only names (D-0026). This is the seam Phase 7's
Definition of Done needs — Stage 1 cannot contain a backend, so the self-hosted
front end has to hand MIR to the C++ one. Both stages emit the section, so the
differential test covers it.

The reader now exists too: **`anvilc --from-mir`** (`compiler/src/mir/parse.cpp`)
reads MIR text back into a module and hands it to the backend unchanged, so a
module read from text takes exactly the same path as one the front end lowered
(D-0028). It sits beside the front end, not inside a backend, so invariant 1 is
untouched. `bootstrap.mir_roundtrip` holds it to two properties: printing,
reading and reprinting is byte-identical on every module in the tree, and every
golden test compiled *through MIR text* produces the same stdout and exit code
as one compiled directly. The second property is the one that matters, and is
what found `ret` and `ptradd` printing no type — a perfect round-trip over a
module the backend then crashed on.

Stage 1 now **loads its own import graph**: `self-host/loader.anv` resolves
`use a.b` to `a/b.anv` through the same four-step search Stage 0 uses, and
parses the root file plus every transitive import into one shared AST arena
(D-0029). One arena means node ids are unique program-wide, so the per-node side
tables in sema stay plain arrays; each file keeps its own source buffer, so a
name window only means something paired with the `ast.Unit` it came from. The
differential test now compares the `--emit=ast` dump of *every* module in the
graph rather than the root block alone, which pins the loader's search order and
its depth-first walk order to Stage 0's.

Stage 1's checker now works on **the whole program**: each module gets its own
top-level scope, `use` binds an alias for another module's, and a name window
means something only paired with the unit it came from (D-0030). The typed-AST
comparison no longer skips files with imports — it covers 28 of the 32 `.anv`
files in the tree rather than 13, the whole self-host front end and stdlib
included. It also gained a property the dumps cannot express: both stages must
agree on **whether a program is valid at all**, because a Stage 1 that accepts
more than Stage 0 prints the same thing for every program that *is* valid.

Opening those files up found a bug that had been there since the sema port:
`fn(^IntList, fn(i32, i32) -> bool)` resolved as `fn(^IntList, i32)`. Parameter
type ids were appended straight to the type table's shared list, and resolving a
function-pointer parameter appends a window of its own in the middle of the
outer one — the same shape as D-0023 and the MIR call-operand bug, and the
fourth time a gap in the corpus hid a real defect. The one file in the tree with
a function-pointer parameter also had an import, so nothing compared it.
`tests/bootstrap/corpus/fn_pointers.anv` is the single-module case that now
does.

Stage 1's lowering now covers **the whole program** too: every module in the
import graph goes into one MIR module, globals first and then functions, in load
order with the root first (D-0031). Every name and literal spelling the MIR
printer needs carries the source buffer it points into, and a link name is built
from the module that *declares* the symbol. The MIR comparison no longer skips
files with imports: it covers every `.anv` file that type-checks (30 of 35)
rather than the 14 import-free ones. `tests/bootstrap/corpus/cross_module.anv`
and `corpus/parts/` are the inputs written for it. Stage 1's MIR for
`multi_file` and for the self-hosted front end itself has been compiled through
`--from-mir` and behaves like the Stage 0 build.

Getting there required two language fixes rather than workarounds: `sizeof(T)`
(D-0021), without which a growable array of `Token` could not be allocated
portably — it resolves in the backend from the target's data layout, so
`sizeof(Node)` is 16 on x86-64 and 8 on wasm32 from one MIR module — and making
module-qualified constants adapt to the expected type (D-0022).

| Stage 1 component | Source                    | State                               |
| ----------------- | ------------------------- | ----------------------------------- |
| Token kinds       | `self-host/token.anv`     | **done**, names pinned to Stage 0   |
| Lexer             | `self-host/lexer.anv`     | **done**, differentially verified   |
| Driver            | `self-host/main.anv`      | **done**, same command line as Stage 0 |
| Diagnostics       | `self-host/{diag,messages,suggest}.anv` | **done**, output identical to Stage 0's |
| OS layer          | `self-host/platform/{windows,macos,posix,browser}/` | **done**, tested on all three systems and in Node |
| Module loader     | `self-host/loader.anv`    | **done**, import order verified     |
| Parser / AST      | `self-host/{ast,parser}.anv` | **done**, differentially verified |
| Sema              | `self-host/{types,sema}.anv` | **done**, whole-program           |
| MIR lowering      | `self-host/{mir,lower}.anv` | **done**, whole-program           |

**Phase 6 complete (2026-07-23) — cross-compilation proven, diagnostics upgraded.**
The same Anvil source now compiles and *runs* on two genuinely different
architectures: the x86-64 host and **wasm32** (32-bit pointers, freestanding, linked
with `wasm-ld`, executed under Node). `cross.portable` is the automated DoD proof —
it builds one program for both triples, runs both, and requires each to match its
expectations *and* the two to agree with each other; both produce `1359/anvil/23`
and exit 42. Codegen needed no changes for the new target, which is the strongest
evidence so far that the portability boundary is real (D-0019). Diagnostics gained
secondary-span notes, typo suggestions, and an error summary (D-0020), flowing
through to the editor as LSP related information. 12 CTest suites green. Next:
**Phase 7 — the self-hosting port**, starting with the lexer.

**Phase 5 (2026-07-22) — the language is feature-complete for v1.** Every
§6.4 capability is implemented end to end and golden-tested: structs and choices
(with `Choice.Case` construction and `match`), arrays, slices/`str` with writable
`.ptr`/`.len`, pointers + manual allocation through `std.mem`, recursion, file I/O
with a choice-based result, the whole-program module system (`use`, D-0018), and
function pointers. Aggregates follow the memory-form convention of D-0017 (internal
byval/sret; extern signatures reject aggregates by value). The minimal stdlib lives
in `stdlib/std/`: `mem`, `io`, `str`, `buf`. `tests/golden/multi_file.anv` is the
DoD flagship: six files, a local IntList module sorted through a function-pointer
comparator, a growable buffer, and a file roundtrip checked via `match`. 11 CTest
suites green (145 unit cases / 893 assertions, 8 golden programs, layering guard,
JSON-diagnostics contract). Next: **Phase 6 — tooling & cross-compilation** (the
`--emit`/`-O`/`--target` surface already exists; what remains is proving a second
target end to end and polishing diagnostics).

| Stage                  | Component                                   | State           |
| ---------------------- | ------------------------------------------- | --------------- |
| Source & diagnostics   | `SourceManager`, `Span`, diagnostics engine | **done** (Phase 1) |
| Lexer                  | `Lexer`, `Token`, terminator insertion      | **done** (Phase 1) |
| Parser / AST           | `Parser`, `ast::` nodes + S-expr printer    | **done** (Phase 2) |
| Sema                   | `sema::Sema` → `SemaResult` typed-AST tables | **done** (Phase 3, single-file) |
| MIR                    | `mir::Module` + `mir::lowerProgram` + printer | **done** (Phase 5, full language) |
| Backend interface      | `backend::CodegenBackend`                   | **done** (Phase 4) |
| LLVM backend           | `LLVMBackend` (verifier, new PM, TargetMachine) | **done** (Phase 5, aggregates) |
| Linker integration     | `platform::runProcess` + C driver discovery | **done** (Phase 4) |
| Driver / CLI           | `anvilc` + module loader (`use` resolution) | **done** (Phase 5) |
| Standard library       | `stdlib/std/{mem,io,str,buf}.anv`           | **minimal, per charter** (Phase 5) |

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
   *interface* and on `createLLVMBackend()`, never on LLVM types. Enforced two ways:
   CMake keeps `${LLVM_INCLUDE_DIRS}` PRIVATE to `anvil_backend_llvm`, and the
   `layering` CTest (`tools/check_layering.py`) fails the suite on any stray include.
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
| LLVM            | **22.1.5**, official `clang+llvm-22.1.5-x86_64-pc-windows-msvc` dev archive |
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
| `anvil_diagnostics` | static lib | `SourceManager`, `Span`, `DiagnosticEngine`, error-code registry (`codes.def`) + snippet renderer (LLVM-free) |
| `anvil_lexer`       | static lib | `Token`/`TokenKind`, pull `Lexer` with terminator insertion (LLVM-free) |
| `anvil_ast`         | static lib | `ast::` node set (variant-based) + S-expression printer (LLVM-free) |
| `anvil_parser`      | static lib | recursive-descent + Pratt `Parser` with error recovery (LLVM-free) |
| `anvil_sema`        | static lib | interned `Type`s, symbol tables, checker producing `SemaResult` (LLVM-free) |
| `anvil_mir`         | static lib | `mir::Module`, AST→MIR lowering, MIR text printer (LLVM-free) |
| `anvil_loader`      | static lib | `ModuleLoader`: follows `use` from a root file to a whole parsed program (LLVM-free) |
| `anvil_platform`    | static lib | the only code that branches on OS: subprocess, exe path, linker discovery |
| `anvil_backend_llvm`| static lib | the only code allowed to include LLVM headers; links LLVM component libs |
| `anvilc`            | executable | driver: parse → sema → MIR → backend → link                  |
| `anvilc1`           | custom     | the self-hosted compiler (`self-host/`), built by `anvilc-snapshot` |
| `anvilc-snapshot`   | custom     | `self-host/snapshot/` turned into a program by `anvilc --from-mir`; only builds `anvilc1` (D-0052) |
| `anvil_tool`        | static lib | what the tools share: asking `anvilc1`, JSON, manifest, reference pages (no front end, D-0046) |
| `anvil`             | executable | project tool; runs the `anvilc1` beside it (D-0033) |
| `anvil-lsp`         | executable | language server over stdio (LLVM-free) |
| `anvil-repl`        | executable | `anvil repl`: entries to whole programs to JIT-compiled modules; links the backend, unlike `anvil` |
| `catch2`            | static lib | vendored Catch2 amalgamated                                  |
| `anvil_unit_tests`  | executable | Catch2 unit tests (`tests/unit/*.cpp`); registered with CTest |

### Testing layers

| CTest name        | What it covers                                                       |
| ----------------- | -------------------------------------------------------------------- |
| `unit_tests`      | Catch2: diagnostics, lexer, parser (S-expr golden ASTs), sema, MIR (golden MIR text) |
| `golden.<name>`   | One `tests/golden/<name>.anv` each: compiled by `anvilc`, run, stdout + exit code compared against expectations in its own header comments (`tests/golden/run_golden.py`) |
| `golden_debug.<name>` | The `golden` programs built with `-g --checks`, which must not change what they do |
| `cross.<name>`    | One source, built for the host **and** wasm32, both run, both required to agree (`tests/cross/run_cross.py`; needs `node` + `wasm-ld`, skipped with a warning otherwise) |
| `layering`        | The portability boundary (invariant 1), and that no tool includes the C++ front end (D-0046) |
| `driver.check_json` | The JSON diagnostics contract the language server depends on       |
| `driver.explain`  | Every error code's wrong/right examples, and that DIAGNOSTICS.md is current |
| `tool.query`      | What `anvilc1 query` answers: the formatter's rules, every kind of question, and that damaged sources get an answer too |
| `tool.anvil`      | The `anvil` command end to end: new, run, test, fmt, watch, dependencies, exit codes |
| `tool.lsp`        | The language server over its real protocol: diagnostics, hover, definition, completion, and every prefix of a program as if typed (needs `node`) |
| `tool.fmt_sources` | `anvil fmt` over every `.anv` file here: no token changes, a second pass changes nothing, and `stdlib/` is already formatted |
| `driver.debug`    | Panic messages and traces, debug info through gdb or lldb, and that neither flag leaks into default output |
| `tool.repl`       | A scripted REPL session: values, redefinition, errors, crashes |
| `tool.playground` | The playground's server and runtime: every tour example, panics, limits |
| `tool.browser_compiler` | The website's playground: `anvilc1` as wasm and `playground/codegen.js` give programs that behave as LLVM's do, `anvilc1` itself among them |
| `docs.*_examples` | Compiles every example in the documents, checks that fragments parse, and runs the programs that show their output |
| `docs.cli_reference` | `docs/CLI.md` has every command and option that the programs' own help lists |
| `stage1.<name>`   | The `golden`, `cross`, `driver` and `docs` tests again, debug builds included, with the Stage 1 binary as the compiler (D-0038) |
| `stage1.unit.<name>` | Stage 1's own unit tests, in Anvil (`tests/stage1/<name>_test.anv`): its lexer, parser, checker, lowering, diagnostics, suggestions and loader, called directly and built by Stage 1 (D-0050) |
| `stage1.recorded`, `stage2.recorded` | The compiler prints what `tests/stage1/recorded/` says: tokens, trees, types and MIR of the corpus and the golden programs, and every error message (D-0050) |
| `bootstrap.stages` | The compiler built by itself is the same compiler: MIR of Stages 1 to 3, objects and executables of Stages 2 and 3 at `-O0`, at `-O2`, with `--checks` and with `-g`, behaviour of Stage 1 against Stage 2 on every `.anv` file, and negative controls (D-0043) |
| `bootstrap.snapshot` | `self-host/snapshot/` is what the snapshot before it makes of the source it was committed with; needs Git history, and is skipped without Git (D-0052) |
| `stage2.<name>`   | What `stage1.<name>` runs, plus `stage2.driver` and `stage2.diagnostics` (against Stage 1), on the compiler that Stage 1 built. `ctest` runs `bootstrap.stages` first, which builds it |
| `bootstrap.diagnostics` | Stage 0 and Stage 1 print identical diagnostics, text and JSON, for invalid programs: `diagnostics_cases.txt`, which must reach every message in `self-host/messages.anv`, and seeded random mutations of valid programs |
| `bootstrap.stage1_driver` | The binary under test really is Stage 1 and passes nothing but MIR text to its code generator; argument quoting, exit codes, temporary files; 64 command lines in step with Stage 0, `explain` among them; the golden runner fails when the code generator is broken |
| `bootstrap.flags` | Stage 0 and Stage 1 agree with `-g`, with `--checks` and with both: MIR and LLVM IR of every `.anv` file, objects for four targets, and what a program prints for each way a check can fail; six deliberately broken Stage 1s are caught (D-0044) |
| `bootstrap.mir_roundtrip` | MIR text is a faithful serialization: print/read/reprint is byte-identical on every module, with and without positions; debug info survives the detour unchanged; and every golden test compiled through MIR text behaves identically to one compiled directly (D-0028) |
| `bootstrap.stage1_diff` | Stage 0 vs the Anvil Stage 1 front end: identical tokens on every `.anv` file, identical ASTs — of every module in the import graph, which also pins the loader's walk order (D-0029) — on every parseable one, and identical typed ASTs and identical whole-program MIR on every checkable one (D-0022..D-0031), and the same accept-or-reject verdict on all of them — the one property the dumps cannot carry, since they only compare programs both stages accept. `tests/bootstrap/corpus/` holds inputs written specifically to make a wrong implementation diverge — each one added because a negative control passed without it |

### Cross-compilation

`--target=<triple>` drives everything below the portability boundary; the front end
is unaware of it. Two paths exist for turning an object into a final artifact
(D-0019):

| Target family | Linker            | Notes                                                |
| ------------- | ----------------- | ---------------------------------------------------- |
| native        | `clang`/`gcc`/`cc` (`ANVIL_CC`) | The C driver knows where the platform CRT and default libraries live. |
| `wasm32`/`wasm64` | `wasm-ld` (`ANVIL_WASM_LD`) | Freestanding: `--no-entry --export=main --allow-undefined`, so `extern` declarations become embedder imports. Output defaults to `.wasm`. |

`-Xlink <arg>` passes anything else straight to the linker. `--print-targets` lists
the architectures this build supports (a `CodegenBackend` query, so the driver still
sees no LLVM type).

### Developer tooling

- **`anvilc --check --diagnostics=json`** — the machine-readable interface for
  editors and tools (D-0016): parse + sema only (never lowering, so no false
  "Phase 5" errors), versioned JSON diagnostics on stdout with 1-based positions.
- **`anvilc1 query`** — how the tools learn about source code (D-0046): one question, one
  JSON object. `self-host/query.anv` describes it, `tools/anvil/compiler.hpp` asks.
- **`tools/anvil/`** — the `anvil` command. Compiling, formatting and finding tests all
  run `anvilc1` as a separate process.
- **`anvilc --checks`** — lowering adds bounds, null and division checks, plus a chain of
  frames for traces, as ordinary MIR calling `std.panic` (D-0035). No backend knows of it.
- **`anvilc -g`** — `debug_info.cpp` turns the spans and slot names in MIR into DWARF, or
  CodeView for MSVC targets. MIR text carries them when `-g` is given (D-0044).
- **`tools/anvil/docs.cpp`** — the reference page of `anvil doc` (D-0037).
- **`playground/`** — an editor page and a C runtime in JavaScript, which runs programs in the browser.
  A Python server compiles them (D-0040), or on the website `anvilc1` as wasm (D-0053).
- **`www/`** — the documentation website (D-0048). The `Website` workflow builds the compiler
  from source, because the site needs it for the standard library's reference, the compiler
  output on the error pages and the programs behind the Run buttons.
- **`tools/release/`** — `package.py` packs a build into the download for its system. The
  `Release` workflow runs it, tries the result on a fresh machine and attaches it to the
  release (D-0049).
- **`tools/anvil-repl/`** — `anvil repl`: MIR from `anvilc1`, run on `backend::JitSession`
  (LLVM ORC; D-0036).
- **`tools/anvil-lsp/`** — the language server (D-0034). `analysis.cpp` answers from
  what `anvilc1` says about the file being edited, `buffers.cpp` shows it the unsaved
  text, and `server.cpp` is only the protocol.
- **`tools/vscode-anvil/`** — the VS Code extension: TextMate highlighting, snippets,
  and a client that finds and starts `anvil-lsp`.

### Toolchain fixup (Windows)

The official LLVM Windows release hardcodes the DIA SDK path of the machine that
built it (`.../Visual Studio/2022/Enterprise/DIA SDK/...`) into `LLVMDebugInfoPDB`'s
link interface. The root `CMakeLists.txt` rewrites that stale entry to the local DIA
SDK (found via `VSINSTALLDIR`) or drops it — see D-0014.

Every stage is its own static library, so the dependency direction in invariant 1 is
enforced by the link graph rather than by convention.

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
