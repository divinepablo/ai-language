# The Anvil Language Reference

> **Status.** This document describes the Anvil language as designed and, where marked,
> as implemented. During early phases it is partly a design specification: each section
> carries an *Implemented since:* marker once the compiler actually accepts the
> construct. Grammar productions are EBNF. Decisions and rationale live in
> [DECISIONS.md](DECISIONS.md); this document states only the rules.
>
> **Looking to learn the language rather than look up a rule?** Read
> [docs/GUIDE.md](docs/GUIDE.md) instead — it covers the same ground in the order
> you need it, with worked, tested examples.
>
> Current implementation status: **the full v1 language is implemented end to end
> (Phases 1–5)**: every construct in this document lexes, parses, type-checks, and
> compiles to running native code, including structs, choices + `match`, arrays,
> slices/`str`, pointers with manual allocation, function pointers, multi-file
> modules (§8), and C FFI. The minimal stdlib lives in `stdlib/std/` (`mem`, `io`,
> `str`, `buf`).

---

## 1. Source files and modules

An Anvil source file uses the `.anv` extension and is UTF-8 encoded. A file begins with
a `module` declaration naming the module it belongs to, optionally followed by `use`
imports, followed by top-level declarations:

```anvil
module geometry

use std.io

# ... declarations ...
```

The module system replaces C's textual `#include`. Its full semantics (multi-file
modules, visibility, name lookup through `use`) are in §8.

## 2. Lexical structure

*Implemented since: Phase 1 (`compiler/src/lexer/`). See D-0005, D-0006, D-0008, D-0010.*

### 2.1 Character set

Source is UTF-8. Outside of comments and string literals, only ASCII is significant.
The whitespace characters are space (U+0020), horizontal tab, carriage return, and
newline. Newlines are significant (§2.3); other whitespace only separates tokens.

### 2.2 Comments

A comment starts with `#` and runs to the end of the line. There are no block comments.

```anvil
# this is a comment
x := 1   # so is this
```

### 2.3 Statement termination

Statements are terminated by newlines. A newline produces a statement terminator token
if and only if the token immediately before it can end a statement:

- an identifier or literal (integer, float, string, character, `true`, `false`)
- a closing bracket: `)`, `]`, `}`
- the postfix dereference operator `^`
- the keywords `return`, `break`, `continue`
- a primitive type name (e.g. in `x: i32` at end of line)

Otherwise the newline is ordinary whitespace. This gives natural line continuation
after binary operators, commas, and opening brackets:

```anvil
total := first_part +
         second_part          # continuation: line ends with '+'

values := make_list(1, 2,
                    3, 4)     # continuation: line ends with ','
```

End of file also terminates a trailing statement, so a file need not end with a
newline. A semicolon `;` is an explicit statement terminator with identical meaning;
it is legal anywhere a newline terminator is, but not idiomatic Anvil. Consecutive
terminators collapse: blank lines and `;` followed by a newline do not produce empty
statements.

One deliberate consequence: because identifiers and type names end statements, an
opening brace must sit on the same line as its declaration or control-flow header
(`main :: fn() -> i32 {` — never Allman-style braces on the next line).

### 2.4 Identifiers

```ebnf
identifier = ( letter | "_" ) { letter | digit | "_" } ;
letter     = "A"…"Z" | "a"…"z" ;
digit      = "0"…"9" ;
```

Identifiers are case-sensitive. Keywords (§2.5) may not be used as identifiers.

### 2.5 Keywords

```
module  use     fn      struct  choice  extern
return  if      else    while   for     in
match   break   continue
true    false   cast    sizeof
```

Primitive type names (§3.1) are also reserved:

```
i8  i16  i32  i64  u8  u16  u32  u64  f32  f64  bool  usize  isize
```

### 2.6 Literals

**Integer literals.** Decimal by default; `0x` hexadecimal, `0o` octal, `0b` binary.
Underscores may separate digits for readability (`1_000_000`, `0xFF_FF`). An underscore
may not lead the digit string.

**Float literals.** Decimal digits with a decimal point (`3.14`, `0.5`) and optional
exponent (`1.5e10`, `2e-3`). A leading or trailing bare `.` is not a float
(`.5` and `5.` are errors).

**String literals.** Double-quoted, UTF-8, no implicit null terminator. Escapes:
`\n` `\t` `\r` `\0` `\\` `\"` `\'` and `\xNN` (two hex digits).

**Character literals.** Single-quoted, one character or escape (`'a'`, `'\n'`, `'\x41'`);
the value is the code unit as a `u8`. Multi-byte characters in a char literal are an
error in v1.

```ebnf
int_lit    = dec_lit | hex_lit | oct_lit | bin_lit ;
dec_lit    = digit { digit | "_" } ;
hex_lit    = "0x" hexdigit { hexdigit | "_" } ;
oct_lit    = "0o" octdigit { octdigit | "_" } ;
bin_lit    = ( "0b" ) bindigit { bindigit | "_" } ;
float_lit  = dec_lit "." dec_lit [ exponent ] | dec_lit exponent ;
exponent   = ( "e" | "E" ) [ "+" | "-" ] dec_lit ;
string_lit = '"' { string_char | escape } '"' ;
char_lit   = "'" ( char_char | escape ) "'" ;
escape     = "\\" ( "n" | "t" | "r" | "0" | "\\" | '"' | "'" | "x" hexdigit hexdigit ) ;
```

### 2.7 Operators and punctuation

```
:   :=  ::  =   ->  ..
+   -   *   /   %
+=  -=  *=  /=  %=
==  !=  <   <=  >   >=
&&  ||  !
&   |   ~   <<  >>
&=  |=  ~=  <<= >>=
^   .   ,   ;
(   )   [   ]   {   }
```

Notes: `^` is the pointer type constructor and the *postfix* dereference operator;
unary `&` is address-of; binary `~` is bitwise xor and unary `~` is bitwise complement
(the `^` symbol being spent on pointers). There are no `++`/`--`.

## 3. Types

### 3.1 Primitive types

Fixed-width integers `i8 i16 i32 i64` (signed, two's complement) and `u8 u16 u32 u64`
(unsigned); `usize`/`isize` are the pointer-width unsigned/signed integers; IEEE-754
`f32 f64`; `bool` with values `true`/`false`. There is no implicit numeric conversion.
The only conversion form is the builtin cast expression:

```anvil
n := cast(i64, count)      # numeric <-> numeric (also bool -> numeric)
p := cast(^Node, raw)      # pointer <-> pointer
a := cast(usize, p)        # pointer <-> usize/isize
```

Anything else (`int -> bool`, struct casts, …) is an error; use comparisons or field
access instead.

### 3.2 Composite types

```ebnf
type = primitive_type
     | identifier            (* named type: struct/choice *)
     | "^" type              (* pointer *)
     | "[" int_lit "]" type  (* fixed-size array, a value type *)
     | "[" "]" type          (* slice: pointer + length *)
     | "fn" "(" [ type { "," type } ] ")" [ "->" type ] ;  (* function pointer *)
```

Examples: `^i32`, `[16]u8`, `[]u8`, `^^Node`, `fn(i32, i32) -> i32`.

### 3.3 Struct and choice types

```anvil
Point :: struct {
    x: i32
    y: i32
}

Shape :: choice {
    Circle(radius: f32)
    Rect(w: f32, h: f32)
    Empty
}
```

`struct` is a nominal product type (C-struct layout rules, target ABI compatible).
`choice` is a nominal tagged union: a discriminant plus payload storage; inspected with
`match` (§6.4). Field/case lists are newline-separated; commas are accepted as
separators in single-line forms.

Choice values are built by naming the case on the type (function-call syntax for
payload cases, bare for empty ones):

```anvil
s := Shape.Circle(2.5)
e := Shape.Empty
```

A payload case must be called with exactly its payload arity; an empty case must not
be called. Structs and choices may contain themselves only through pointers — a
by-value cycle is a compile error ("contains itself by value").

### 3.4 Slices and `str`

A slice `[]T` is a two-member header: `.ptr` (a `^T`) and `.len` (a `usize`). Both
members are readable *and writable*, which is v1's construction story:

```anvil
tail: str
tail.ptr = greeting.ptr + 7
tail.len = greeting.len - 7
```

`str` is the builtin name for `[]u8` — the length-carrying string type. A string
literal is a `str`; where a `^u8` is expected it adapts to a NUL-terminated C string
instead (both forms share storage), so libc calls take literals directly. Indexing
`s[i]` reads bytes; an index out of bounds is
undefined behavior (C-level language). Builds made with `--checks` stop with a message.

## 4. Declarations

All declarations are name-first (D-0006):

```ebnf
var_decl   = identifier ":" type [ "=" expression ] terminator
           | identifier ":=" expression terminator ;
const_decl = identifier "::" ( expression | fn_def | struct_def | choice_def | extern_def ) ;
```

- `name: T = expr` — variable of type `T`, initialized with `expr`.
- `name: T` — variable of type `T`, **zero-initialized** (D-0007).
- `name := expr` — variable, type inferred from `expr`.
- `name :: expr` — compile-time constant; also the form that defines functions, types,
  and extern bindings. Constants are immutable and require no runtime storage.
  Their order does not matter: a constant expression may use a constant defined later
  in the file, or `module.NAME` from an imported one. A constant whose value depends on
  itself is an error (D-0041).

Variables are mutable. Assignment is `=`; compound assignment operators combine an
arithmetic/bitwise operator with `=`.

## 5. Functions

```anvil sketch
distance_sq :: fn(a: Point, b: Point) -> i32 {
    dx := a.x - b.x
    dy := a.y - b.y
    return dx * dx + dy * dy
}

log_line :: fn(level: i32) {      # no '->': returns nothing
    ...
}
```

```ebnf
fn_def    = "fn" "(" [ param { "," param } ] ")" [ "->" type ] block ;
param     = identifier ":" type ;
```

Functions are values only in the function-pointer sense (`f := distance_sq` yields a
`fn(Point, Point) -> i32`); there are no closures in v1. Recursion is fully supported.
`extern` bindings declare foreign functions, which are called with the platform's
standard C calling convention:

```anvil
puts :: extern fn(s: ^u8) -> i32
```

Anvil functions likewise use the C calling convention, so an Anvil function can be
called from C without a shim. **Variadic C functions cannot be declared in v1** — an
`extern` declaration describes a fixed parameter list, and calling a variadic function
(such as `printf`) through one is an ABI mismatch. Use non-variadic entry points like
`puts` for now; variadic FFI is a possible later extension.

## 6. Statements and expressions

### 6.1 Blocks and control flow

Braces delimit blocks and are mandatory; conditions take no parentheses:

```anvil
if n <= 1 {
    return 1
} else if n == 2 {
    return 2
} else {
    return fib(n - 1) + fib(n - 2)
}

while i < len {
    i += 1
}

for i in 0..n {      # half-open range: 0, 1, …, n-1
    total += data[i]
}
```

`break` and `continue` operate on the innermost loop. Composite literals (§6.3) may not
appear at the top level of a control-flow condition; parenthesize them
(`if p == (Point{ x: 0, y: 0 }) { … }`) — this keeps the paren-free condition grammar
unambiguous.

### 6.2 Operators and precedence

From loosest to tightest binding:

| Level | Operators                          | Associativity |
| ----- | ---------------------------------- | ------------- |
| 1     | `\|\|`                             | left          |
| 2     | `&&`                               | left          |
| 3     | `==` `!=` `<` `<=` `>` `>=`        | left          |
| 4     | `\|`                               | left          |
| 5     | `~` (xor)                          | left          |
| 6     | `&`                                | left          |
| 7     | `<<` `>>`                          | left          |
| 8     | `+` `-`                            | left          |
| 9     | `*` `/` `%`                        | left          |
| 10    | unary `-` `!` `~` `&` (address-of) | prefix        |
| 11    | `^` (deref) `.` `[i]` `f(args)`    | postfix       |

`..` (range) appears only in `for` headers in v1 and has no precedence interactions.

### 6.3 Expressions

Literals, identifiers, parenthesized expressions, function calls `f(a, b)`, member
access `p.x`, indexing `a[i]`, composite literals `Point{ x: 1, y: 2 }` (unmentioned
fields are zero-initialized), address-of `&x`, dereference `p^`, casts
`cast(T, expr)` (§3.1), and `sizeof(T)`, which yields the size in bytes of `T` as a
`usize` (§6.5). Pointer arithmetic: `p + n` / `p - n` scale by the pointee
size, C-style; `p[i]` is `(p + i)^`.

### 6.4 `match`

*Implemented since: Phase 5.*

`match` inspects an integer or `choice` value. An arm is `pattern -> block`. Patterns
are: `_` (wildcard), an integer or character literal, a bare case name (`Empty` —
ignores any payload), or a case name binding the payload fields in order
(`Circle(r)`, arity must match). Integer matches require a `_` arm; choice matches
must cover every case or include `_`; duplicate arms are errors. Binders are new
variables scoped to their arm.

```anvil
match shape {
    Circle(r)  -> { area = 3 * r * r }
    Rect(w, h) -> { area = w * h }
    Empty      -> { area = 0 }
}
```

### 6.5 Typing rules

*Implemented since: Phase 3 (`compiler/src/sema/`).*

- **No implicit conversions.** Operand types must match exactly; `i32 + i64` is an
  error. The exceptions are *literals* (and named constants, which behave like
  literals): an integer literal adapts to the expected integer or float type where one
  exists and the value fits (`x: u8 = 255` is fine, `x: u8 = 300` is an error;
  `-128` fits `i8`), otherwise it defaults to `i32` (`i64`/`u64` when too large);
  float literals default to `f64`; character literals to `u8`.
- Arithmetic `+ - * /` requires matching numeric operands; `%` matching integers.
  `ptr + int` and `ptr - int` scale by pointee size. Comparisons require matching
  operand types and yield `bool` (`==`/`!=` also work on `bool`; ordering does not).
  `&& || !` are `bool`-only. `& | ~ << >>` are integer-only (shift counts may be any
  integer type; the result takes the left operand's type).
- Unary `-` applies to signed integers and floats only (negating unsigned values is an
  error — cast first). `&x` requires an addressable expression; `p^` requires a
  pointer.
- Assignment targets must be lvalues: a variable/parameter, a dereference, an
  element/field of an lvalue, or an element behind a pointer/slice. Constants and
  functions are not assignable.
- A function with a return type must return on all control-flow paths (conservative
  analysis: `if` needs both branches, loops don't count, `match` counts when all arms
  return).
- `match` requires an integer or `choice` scrutinee. Integer matches need a `_` arm;
  choice matches must cover every case or include `_`. A bare case pattern
  (`Circle -> …`) ignores the payload; a parenthesized pattern must bind exactly the
  payload arity. Duplicate arms are errors.
- Array sizes, `::` constant initializers, and global initializers must be constant
  expressions (integer folding is untyped u64 arithmetic with wraparound; float/bool
  constants are literal-only in v1). They may name integer constants, in any order and
  from any imported module.
- `sizeof(T)` has type `usize` for every `T`. It is an ordinary value, not a
  literal, so it does **not** adapt to other integer types — `n: i32 = sizeof(i32)`
  is an error. Its *value* is fixed by the target's data layout and so is only
  known once a target is chosen: it stays symbolic through MIR and is resolved by
  the backend (D-0021). `sizeof(^T)` always equals `sizeof(usize)`.
- A string literal types as `str` and adapts to `^u8` (gaining a NUL terminator)
  where one is expected — see §3.4.
- There is no `null` literal; test pointers with `cast(usize, p) == 0`.
- `extern` signatures may not take or return aggregate types (structs, choices,
  arrays, slices) **by value** — Anvil's internal aggregate convention is not the
  platform C struct ABI (D-0017). Pass pointers across the FFI boundary.
- Anvil-to-Anvil aggregate parameters and returns are true by-value copies: callee
  mutation of a parameter is invisible to the caller, and `a := b` copies the whole
  aggregate.

## 7. Memory model

Manual memory management; no GC. `alloc`/`free`-style primitives are provided by the
minimal stdlib (initially wrapping libc `malloc`/`free` via FFI). Pointers are raw;
dereferencing invalid pointers is undefined behavior exactly as in C. Zero-initialization
of declared variables (D-0007) is the only defined-by-default concession.

## 8. Modules and imports

*Implemented since: Phase 5 (D-0018).*

One `.anv` file is one module, and its `module a.b` header must match how it is
imported: `use a.b` loads `a/b.anv`, searched in the importing file's directory, the
root file's directory, each `;`-separated `ANVIL_PATH` entry, and the standard
library shipped next to the compiler. Compilation is whole-program: the driver loads
the transitive import graph and compiles it as one unit, so declaration order never
matters, within or across modules. Cyclic imports are an error.

The last path segment becomes the module alias. Through it, every public top-level name
of the imported module is accessible:

```anvil sketch
use std.io

r: io.ReadResult            # qualified type
match io.read_file(path) {  # qualified function
    Ok(data) -> { ... }
    Err(code) -> { ... }
}
x := io.ReadResult.Err(2)   # qualified choice construction
```

**Visibility** (D-0051). A top-level name is private to its module unless its declaration
starts with `pub`. Using another module's private name is an error (E0205).

```anvil
pub area :: fn(s: Square) -> i32 { return scale(s.side) }   # for everyone
scale :: fn(n: i32) -> i32 { return n * n }                 # for this module
```

- The fields of a struct and the cases of a choice are as visible as the type itself.
- Visibility is about writing a name. A public declaration may mention a private type;
  other modules can then hold and pass on values of it.
- A module's imports are not among its names: `a.io` does not reach what `a` imports.
- `main` needs no `pub` to be the program's entry point.
- `pub` is not a keyword. It has this meaning only in front of a top-level declaration.

v1 restriction: cross-module *struct literals* (`io.Point{ ... }`) are not
supported — construct such values through a function in the owning module.

The standard library (charter §6.5: deliberately C-sized) currently provides
`std.mem` (alloc/free/copy over libc), `std.io` (console printing, file
read/write with a choice-based `ReadResult`), `std.str` (`eq`, `to_cstr`,
`from_cstr`), and `std.buf` (`ByteBuf`, a growable byte buffer).

---

## Appendix A — Collected grammar (EBNF)

*Implemented since: Phase 2. This is the grammar the parser actually accepts; the
lexical productions are in §2. `term` is the statement terminator of §2.3 (an inserted
newline terminator, `;`, or end of file) and is optional immediately before a closing
`}`. `sep` separates list items and is a comma or `term`; trailing separators are
allowed everywhere they can appear.*

```ebnf
file         = [ module_decl ] { use_decl } { decl } ;
module_decl  = "module" dotted_name term ;
use_decl     = "use" dotted_name term ;
dotted_name  = identifier { "." identifier } ;

decl         = [ "pub" ] ( fn_decl | extern_decl | struct_decl | choice_decl
             | const_decl | global_decl ) ;
fn_decl      = identifier "::" "fn" "(" [ params ] ")" [ "->" type ] block ;
extern_decl  = identifier "::" "extern" "fn" "(" [ params ] ")" [ "->" type ] term ;
params       = param { "," param } [ "," ] ;
param        = identifier ":" type ;
struct_decl  = identifier "::" "struct" "{" { field sep } "}" ;
choice_decl  = identifier "::" "choice" "{" { choice_case sep } "}" ;
choice_case  = identifier [ "(" { field sep } ")" ] ;
field        = identifier ":" type ;
const_decl   = identifier "::" expr term ;
global_decl  = var_decl ;

var_decl     = identifier ":" type [ "=" expr ] term
             | identifier ":=" expr term ;

block        = "{" { stmt } "}" ;
stmt         = var_decl | assign_stmt | expr_stmt | return_stmt | if_stmt
             | while_stmt | for_stmt | match_stmt | "break" term | "continue" term ;
assign_stmt  = expr assign_op expr term ;
assign_op    = "=" | "+=" | "-=" | "*=" | "/=" | "%="
             | "&=" | "|=" | "~=" | "<<=" | ">>=" ;
expr_stmt    = expr term ;
return_stmt  = "return" [ expr ] term ;
if_stmt      = "if" expr block [ "else" ( if_stmt | block ) ] ;
while_stmt   = "while" expr block ;
for_stmt     = "for" identifier "in" expr ".." expr block ;
match_stmt   = "match" expr "{" { match_arm } "}" ;
match_arm    = pattern "->" block [ sep ] ;
pattern      = int_lit | char_lit
             | identifier [ "(" [ identifier { "," identifier } ] ")" ] ;
               (* the identifier "_" is the wildcard pattern *)

type         = primitive_type | identifier [ "." identifier ]
             | "^" type
             | "[" expr "]" type
             | "[" "]" type
             | "fn" "(" [ type { "," type } [ "," ] ] ")" [ "->" type ] ;
               (* the dotted form names a type in an imported module: io.Reader;
                  choice construction (Shape.Circle(x)) is ordinary field/call
                  syntax on a type name and needs no production of its own *)

expr         = binary expression per the precedence table in §6.2 ;
unary        = ( "-" | "!" | "~" | "&" ) unary | postfix ;
postfix      = primary { call_tail | index_tail | field_tail | "^" | struct_lit_tail } ;
call_tail    = "(" [ expr { "," expr } [ "," ] ] ")" ;
index_tail   = "[" expr "]" ;
field_tail   = "." identifier ;
struct_lit_tail = "{" { struct_lit_field sep } "}" ;
                  (* only when the postfix head is a plain identifier, and not at the
                     top level of a control-flow condition — parenthesize there *)
struct_lit_field = identifier ":" expr ;
primary      = int_lit | float_lit | string_lit | char_lit | "true" | "false"
             | identifier | "(" expr ")"
             | "cast" "(" type "," expr ")"
             | "sizeof" "(" type ")" ;
sep          = "," | term ;
```

Notes tied to the implementation:

- `else` must sit on the same line as the preceding `}` (a consequence of terminator
  insertion; the parser gives a targeted diagnostic otherwise).
- Constant declarations (`name :: expr`) are top-level only in v1.
- `use` declarations must precede all other declarations.
