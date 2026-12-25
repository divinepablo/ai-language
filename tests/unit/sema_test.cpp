#include "catch_amalgamated.hpp"

#include "anvil/parser/parser.hpp"
#include "anvil/sema/sema.hpp"

#include <string>

using namespace anvil;

namespace {

struct Checked {
    SourceManager sm;
    DiagnosticEngine diags{sm};
    FileID file;
    ast::SourceFile unit;
    sema::SemaResult result;

    explicit Checked(std::string src) {
        file = sm.addFile("test.anv", std::move(src));
        Parser parser(sm, file, diags);
        unit = parser.parseFile();
        REQUIRE_FALSE(diags.hadError()); // sema tests assume clean parses
        sema::Sema s(sm, diags);
        result = s.analyze(unit);
    }

    /// First sema error message.
    std::string firstError() const {
        for (const Diagnostic& d : diags.diagnostics())
            if (d.severity == Severity::Error)
                return d.message;
        return "";
    }

    LineCol firstErrorPos() const {
        for (const Diagnostic& d : diags.diagnostics())
            if (d.severity == Severity::Error)
                return sm.lineCol(d.span.file, d.span.begin);
        return {};
    }
};

std::string wrapped(const std::string& body) {
    return "module t\nmain :: fn() {\n" + body + "\n}\n";
}

/// Runs sema on statements inside a wrapper fn; returns the first error ("" if clean).
std::string semaError(const std::string& body) { return Checked(wrapped(body)).firstError(); }

} // namespace

// ---------------------------------------------------------------------------
// Positive cases
// ---------------------------------------------------------------------------

TEST_CASE("a representative program type-checks", "[sema]") {
    Checked c("module geometry\n"
              "\n"
              "Point :: struct {\n"
              "    x: i32\n"
              "    y: i32\n"
              "}\n"
              "\n"
              "ORIGIN_X :: 0\n"
              "\n"
              "distance_sq :: fn(a: Point, b: Point) -> i32 {\n"
              "    dx := a.x - b.x\n"
              "    dy := a.y - b.y\n"
              "    return dx * dx + dy * dy\n"
              "}\n"
              "\n"
              "factorial :: fn(n: u64) -> u64 {\n"
              "    if n <= 1 {\n"
              "        return 1\n"
              "    }\n"
              "    return n * factorial(n - 1)\n"
              "}\n"
              "\n"
              "main :: fn() -> i32 {\n"
              "    origin := Point{ x: ORIGIN_X, y: 0 }\n"
              "    p := Point{ x: 3, y: 4 }\n"
              "    d := distance_sq(origin, p)\n"
              "    f := factorial(10)\n"
              "    total := d + cast(i32, f)\n"
              "    return total\n"
              "}\n");
    INFO(c.diags.renderAll());
    REQUIRE_FALSE(c.diags.hadError());
}

TEST_CASE("pointers, arrays, and loops type-check", "[sema]") {
    Checked c("module t\n"
              "SIZE :: 8\n"
              "sum :: fn(data: ^i32, len: i32) -> i32 {\n"
              "    total := 0\n"
              "    for i in 0..len {\n"
              "        total += data[i]\n"
              "    }\n"
              "    return total\n"
              "}\n"
              "main :: fn() -> i32 {\n"
              "    buf: [SIZE]i32\n"
              "    i := 0\n"
              "    while i < 8 {\n"
              "        buf[i] = i * 2\n"
              "        i += 1\n"
              "    }\n"
              "    first := &buf[0]\n"
              "    first^ = 42\n"
              "    return sum(first, 8)\n"
              "}\n");
    INFO(c.diags.renderAll());
    REQUIRE_FALSE(c.diags.hadError());
}

TEST_CASE("function pointers type-check", "[sema]") {
    Checked c("module t\n"
              "add :: fn(a: i32, b: i32) -> i32 {\n"
              "    return a + b\n"
              "}\n"
              "apply :: fn(op: fn(i32, i32) -> i32, x: i32) -> i32 {\n"
              "    return op(x, x)\n"
              "}\n"
              "main :: fn() -> i32 {\n"
              "    cb := add\n"
              "    return apply(cb, 7)\n"
              "}\n");
    INFO(c.diags.renderAll());
    REQUIRE_FALSE(c.diags.hadError());
}

TEST_CASE("choice + match type-checks with binders", "[sema]") {
    Checked c("module t\n"
              "Shape :: choice {\n"
              "    Circle(radius: f64)\n"
              "    Rect(w: f64, h: f64)\n"
              "    Empty\n"
              "}\n"
              "area_ish :: fn(s: Shape) -> f64 {\n"
              "    result := 0.0\n"
              "    match s {\n"
              "        Circle(r) -> { result = 3.0 * r * r }\n"
              "        Rect(w, h) -> { result = w * h }\n"
              "        Empty -> { result = 0.0 }\n"
              "    }\n"
              "    return result\n"
              "}\n");
    INFO(c.diags.renderAll());
    REQUIRE_FALSE(c.diags.hadError());
}

TEST_CASE("extern declarations and string literals", "[sema]") {
    Checked c("module t\n"
              "puts :: extern fn(s: ^u8) -> i32\n"
              "main :: fn() -> i32 {\n"
              "    puts(\"hello\")\n"
              "    return 0\n"
              "}\n");
    INFO(c.diags.renderAll());
    REQUIRE_FALSE(c.diags.hadError());
}

TEST_CASE("literals adapt to expected integer types", "[sema]") {
    REQUIRE(semaError("x: u8 = 255") == "");
    REQUIRE(semaError("x: i64 = 1\ny := x + 1") == "");
    REQUIRE(semaError("x: i8 = -128") == "");
    REQUIRE(semaError("f: f64 = 1") == "");
    REQUIRE(semaError("x: u64 = 18446744073709551615") == "");
}

TEST_CASE("recursive struct through a pointer is fine", "[sema]") {
    Checked c("module t\n"
              "Node :: struct {\n"
              "    value: i32\n"
              "    next: ^Node\n"
              "}\n"
              "main :: fn() {\n"
              "    n := Node{ value: 1 }\n"
              "    n.next = &n\n"
              "    m := n.next^.value\n"
              "    m += 1\n"
              "}\n");
    INFO(c.diags.renderAll());
    REQUIRE_FALSE(c.diags.hadError());
}

// ---------------------------------------------------------------------------
// Name resolution errors
// ---------------------------------------------------------------------------

TEST_CASE("undeclared identifier with location", "[sema]") {
    Checked c(wrapped("x := nope"));
    REQUIRE(c.firstError() == "undeclared identifier 'nope'");
    REQUIRE(c.firstErrorPos() == LineCol{3, 6});
}

TEST_CASE("a name declared as two different things is reported once", "[sema]") {
    // Each of these used to crash the compiler.
    for (const char* first :
         {"f: i32\n", "f :: fn() {\n}\n", "f :: 3\n", "f :: struct {\nx: i32\n}\n"}) {
        Checked c("module t\n" + std::string(first) + "f :: fn(s: str) {\n}\nmain :: fn() {\n}\n");
        REQUIRE(c.firstError() == "redeclaration of 'f'");
        REQUIRE(c.diags.errorCount() == 1);
    }
}

TEST_CASE("redeclaration in the same scope", "[sema]") {
    REQUIRE(semaError("x := 1\nx := 2") == "redeclaration of 'x'");
    REQUIRE(Checked("module t\nf :: fn() {\n}\nf :: fn() {\n}\n").firstError() ==
            "redeclaration of 'f'");
}

TEST_CASE("locals cannot shadow parameters", "[sema]") {
    REQUIRE(Checked("module t\nf :: fn(x: i32) {\nx := 1\n}\n").firstError() ==
            "redeclaration of 'x'");
}

TEST_CASE("unknown type", "[sema]") {
    REQUIRE(semaError("x: Widget") == "unknown type 'Widget'");
}

TEST_CASE("type names are not values and vice versa", "[sema]") {
    Checked c("module t\nPoint :: struct {\nx: i32\n}\nmain :: fn() {\np := Point\n}\n");
    REQUIRE(c.firstError() == "type 'Point' cannot be used as a value");
    REQUIRE(semaError("x: main") == "'main' is not a type");
}

// ---------------------------------------------------------------------------
// Type errors
// ---------------------------------------------------------------------------

TEST_CASE("initializer type mismatch", "[sema]") {
    REQUIRE(semaError("x: i32 = true") == "initializer: expected 'i32', found 'bool'");
}

TEST_CASE("mixed-width arithmetic is rejected", "[sema]") {
    REQUIRE(semaError("a: i32 = 1\nb: i64 = 2\nc := a + b") ==
            "operator '+' requires matching numeric operands, found 'i32' and 'i64'");
}

TEST_CASE("integer literal overflow for annotated type", "[sema]") {
    REQUIRE(semaError("x: u8 = 300") == "integer literal does not fit in type 'u8'");
}

TEST_CASE("conditions must be bool", "[sema]") {
    REQUIRE(semaError("if 1 {\n}") == "condition must be 'bool', found 'i32'");
    REQUIRE(semaError("while 0 {\n}") == "condition must be 'bool', found 'i32'");
}

TEST_CASE("logical and bitwise operator typing", "[sema]") {
    REQUIRE(semaError("x := 1 && 2") ==
            "operator '&&' requires 'bool' operands, found 'i32' and 'i32'");
    REQUIRE(semaError("x := true & false") ==
            "operator '&' requires matching integer operands, found 'bool' and 'bool'");
    REQUIRE(semaError("x := 1.5 % 2.0") ==
            "operator '%' requires matching integer operands, found 'f64' and 'f64'");
    REQUIRE(semaError("x := 1.5 << 2") ==
            "operator '<<' requires integer operands, found 'f64' and 'i32'");
}

TEST_CASE("negating unsigned values is rejected", "[sema]") {
    REQUIRE(semaError("x: u32 = 5\ny := -x") == "cannot negate a value of type 'u32'");
}

TEST_CASE("comparisons require matching types", "[sema]") {
    REQUIRE(semaError("a: i32 = 1\nb: bool = true\nc := a == b") ==
            "comparison requires matching operand types, found 'i32' and 'bool'");
    REQUIRE(semaError("a := true < false") == "values of type 'bool' cannot be ordered");
}

TEST_CASE("pointer misuse", "[sema]") {
    REQUIRE(semaError("x := 5\ny := x^") == "cannot dereference a value of type 'i32'");
    REQUIRE(semaError("y := &7") == "cannot take the address of this expression");
}

TEST_CASE("indexing and member access misuse", "[sema]") {
    REQUIRE(semaError("x := 5\ny := x[0]") == "cannot index a value of type 'i32'");
    REQUIRE(semaError("buf: [4]i32\ny := buf[1.5]") == "index must be an integer, found 'f64'");
    REQUIRE(semaError("x := 5\ny := x.z") == "member access requires a struct, found 'i32'");
}

TEST_CASE("struct field errors", "[sema]") {
    Checked c("module t\nPoint :: struct {\nx: i32\n}\nmain :: fn() {\np := Point{ x: 1 }\n"
              "y := p.z\n}\n");
    REQUIRE(c.firstError() == "type 'Point' has no field 'z'");

    Checked d("module t\nPoint :: struct {\nx: i32\n}\nmain :: fn() {\n"
              "p := Point{ z: 1 }\n}\n");
    REQUIRE(d.firstError() == "unknown field 'z' in struct literal of 'Point'");

    Checked e("module t\nPoint :: struct {\nx: i32\n}\nmain :: fn() {\n"
              "p := Point{ x: 1, x: 2 }\n}\n");
    REQUIRE(e.firstError() == "duplicate field 'x' in struct literal");
}

TEST_CASE("call errors", "[sema]") {
    REQUIRE(semaError("x := 5\nx()") == "cannot call a value of type 'i32'");
    Checked c("module t\nadd :: fn(a: i32, b: i32) -> i32 {\nreturn a + b\n}\n"
              "main :: fn() {\nx := add(1, 2, 3)\n}\n");
    REQUIRE(c.firstError() == "function 'add' takes 2 argument(s), 3 given");
    Checked d("module t\nadd :: fn(a: i32, b: i32) -> i32 {\nreturn a + b\n}\n"
              "main :: fn() {\nx := add(1, true)\n}\n");
    REQUIRE(d.firstError() == "argument 2 to 'add': expected 'i32', found 'bool'");
}

TEST_CASE("invalid casts", "[sema]") {
    Checked c("module t\nPoint :: struct {\nx: i32\n}\nmain :: fn() {\np := Point{ x: 1 }\n"
              "y := cast(i32, p)\n}\n");
    REQUIRE(c.firstError() == "invalid cast from 'Point' to 'i32'");
}

// ---------------------------------------------------------------------------
// Assignment and lvalues
// ---------------------------------------------------------------------------

TEST_CASE("assignment type mismatch", "[sema]") {
    REQUIRE(semaError("x := 1\nx = true") == "assignment: expected 'i32', found 'bool'");
}

TEST_CASE("assignment to non-lvalues", "[sema]") {
    REQUIRE(semaError("1 = 2") == "left side of assignment is not assignable");
    Checked c("module t\nK :: 5\nmain :: fn() {\nK = 6\n}\n");
    REQUIRE(c.firstError() == "cannot assign to constant 'K'");
    Checked d("module t\nf :: fn() {\n}\nmain :: fn() {\nf = f\n}\n");
    REQUIRE(d.firstError() == "cannot assign to a function");
}

// ---------------------------------------------------------------------------
// Control flow
// ---------------------------------------------------------------------------

TEST_CASE("return checking", "[sema]") {
    REQUIRE(Checked("module t\nf :: fn() -> i32 {\nreturn\n}\n").firstError() ==
            "return without a value in a function returning 'i32'");
    REQUIRE(Checked("module t\nf :: fn() {\nreturn 5\n}\n").firstError() ==
            "this function does not return a value");
    REQUIRE(Checked("module t\nf :: fn() -> i32 {\nreturn true\n}\n").firstError() ==
            "return value: expected 'i32', found 'bool'");
}

TEST_CASE("missing return on some path", "[sema]") {
    Checked c("module t\n"
              "f :: fn(x: bool) -> i32 {\n"
              "    if x {\n"
              "        return 1\n"
              "    }\n"
              "}\n");
    REQUIRE(c.firstError() == "function 'f' must return a value on all paths");

    Checked ok("module t\n"
               "f :: fn(x: bool) -> i32 {\n"
               "    if x {\n"
               "        return 1\n"
               "    } else {\n"
               "        return 2\n"
               "    }\n"
               "}\n");
    REQUIRE_FALSE(ok.diags.hadError());
}

TEST_CASE("break and continue outside loops", "[sema]") {
    REQUIRE(semaError("break") == "break outside of a loop");
    REQUIRE(semaError("continue") == "continue outside of a loop");
}

TEST_CASE("for-range bounds must match", "[sema]") {
    REQUIRE(semaError("a: i64 = 10\nfor i in 0..true {\n}") ==
            "for-range bounds must be integers of the same type");
}

// ---------------------------------------------------------------------------
// Constants, globals, array sizes
// ---------------------------------------------------------------------------

TEST_CASE("constant folding feeds array sizes", "[sema]") {
    Checked c("module t\nN :: 4 * 2\nmain :: fn() {\nbuf: [N]i32\nbuf[7] = 1\n}\n");
    INFO(c.diags.renderAll());
    REQUIRE_FALSE(c.diags.hadError());
}

TEST_CASE("constants may be used before they are defined", "[sema]") {
    REQUIRE(Checked("module t\nB :: A + 1\nA :: C * 2\nC :: 4\nbuf: [B]i32\nn: u8 = B\n").firstError() == "");
    REQUIRE(Checked("module t\nS :: struct { cells: [N]i32 }\nN :: 4\n").firstError() == "");
    REQUIRE(Checked("module t\nn: u8 = B\nB :: A\nA :: 300\n").firstError() ==
            "initializer: expected 'u8', found 'i32'");
}

TEST_CASE("a constant that depends on itself is one error", "[sema]") {
    REQUIRE(Checked("module t\nA :: A\n").firstError() == "constant 'A' is defined in terms of itself");
    REQUIRE(Checked("module t\nU :: A + 1\nA :: B\nB :: A\nbuf: [U]i32\ng := B\n").firstError() ==
            "constant 'A' is defined in terms of itself");
}

TEST_CASE("array size must be constant and positive", "[sema]") {
    REQUIRE(semaError("n := 4\nbuf: [n]i32") == "array size must be a constant expression");
    REQUIRE(semaError("buf: [0]i32") == "array size must be positive");
}

TEST_CASE("non-constant initializers for constants and globals", "[sema]") {
    REQUIRE(Checked("module t\nf :: fn() -> i32 {\nreturn 1\n}\nK :: f()\n").firstError() ==
            "constant initializer must be a constant expression");
    REQUIRE(Checked("module t\nf :: fn() -> i32 {\nreturn 1\n}\ng: i32 = f()\n").firstError() ==
            "global initializer must be a constant expression");
}

// ---------------------------------------------------------------------------
// Structs and choices
// ---------------------------------------------------------------------------

TEST_CASE("by-value struct cycles are rejected", "[sema]") {
    Checked c("module t\nA :: struct {\nb: B\n}\nB :: struct {\na: A\n}\n");
    REQUIRE(c.firstError() == "struct 'A' contains itself by value");
}

TEST_CASE("duplicate members", "[sema]") {
    REQUIRE(Checked("module t\nS :: struct {\nx: i32\nx: i32\n}\n").firstError() ==
            "duplicate field 'x' in struct 'S'");
    REQUIRE(Checked("module t\nC :: choice {\nA\nA\n}\n").firstError() ==
            "duplicate case 'A' in choice 'C'");
    REQUIRE(Checked("module t\nf :: fn(a: i32, a: i32) {\n}\n").firstError() ==
            "duplicate parameter 'a'");
}

TEST_CASE("match errors", "[sema]") {
    std::string prelude = "module t\nShape :: choice {\nCircle(radius: f64)\nEmpty\n}\n";

    Checked unknown(prelude + "f :: fn(s: Shape) {\nmatch s {\nSquare -> {\n}\n_ -> {\n}\n}\n}\n");
    REQUIRE(unknown.firstError() == "'Square' is not a case of 'Shape'");

    Checked arity(prelude +
                  "f :: fn(s: Shape) {\nmatch s {\nCircle(a, b) -> {\n}\n_ -> {\n}\n}\n}\n");
    REQUIRE(arity.firstError() ==
            "case 'Circle' has 1 payload field(s), but the pattern binds 2");

    Checked dup(prelude + "f :: fn(s: Shape) {\nmatch s {\nEmpty -> {\n}\nEmpty -> {\n}\n"
                          "_ -> {\n}\n}\n}\n");
    REQUIRE(dup.firstError() == "duplicate match arm for case 'Empty'");

    Checked missing(prelude + "f :: fn(s: Shape) {\nmatch s {\nEmpty -> {\n}\n}\n}\n");
    REQUIRE(missing.firstError() == "match on 'Shape' does not cover all cases");

    Checked noWild("module t\nf :: fn(x: i32) {\nmatch x {\n1 -> {\n}\n}\n}\n");
    REQUIRE(noWild.firstError() == "match on integers requires a '_' arm");

    Checked wrongPat(prelude + "f :: fn(s: Shape) {\nmatch s {\n3 -> {\n}\n_ -> {\n}\n}\n}\n");
    REQUIRE(wrongPat.firstError() == "pattern does not match the scrutinee type");
}

TEST_CASE("choice construction", "[sema]") {
    std::string prelude = "module t\nShape :: choice {\nCircle(radius: f64)\nEmpty\n}\n";

    Checked ok(prelude + "main :: fn() {\na := Shape.Circle(1.5)\nb := Shape.Empty\nb = a\n}\n");
    INFO(ok.diags.renderAll());
    REQUIRE_FALSE(ok.diags.hadError());

    Checked arity(prelude + "main :: fn() {\na := Shape.Circle(1.5, 2.0)\n}\n");
    REQUIRE(arity.firstError() == "case 'Circle' expects 1 argument(s), 2 given");

    Checked argType(prelude + "main :: fn() {\na := Shape.Circle(true)\n}\n");
    REQUIRE(argType.firstError() ==
            "argument 1 to 'Shape.Circle': expected 'f64', found 'bool'");

    Checked calledEmpty(prelude + "main :: fn() {\na := Shape.Empty()\n}\n");
    REQUIRE(calledEmpty.firstError() ==
            "case 'Empty' has no payload; write 'Shape.Empty'");

    Checked bare(prelude + "main :: fn() {\na := Shape.Circle\n}\n");
    REQUIRE(bare.firstError() ==
            "case 'Circle' takes a payload; construct it with 'Shape.Circle(...)'");

    Checked unknown(prelude + "main :: fn() {\na := Shape.Square\n}\n");
    REQUIRE(unknown.firstError() == "'Square' is not a case of 'Shape'");
}

TEST_CASE("by-value cycles through choices are rejected", "[sema]") {
    Checked c("module t\nC :: choice {\nWrap(inner: C)\nDone\n}\n");
    REQUIRE(c.firstError() == "choice 'C' contains itself by value");

    Checked ok("module t\nC :: choice {\nWrap(inner: ^C)\nDone\n}\n");
    INFO(ok.diags.renderAll());
    REQUIRE_FALSE(ok.diags.hadError());
}

TEST_CASE("extern signatures reject aggregates by value", "[sema]") {
    Checked param("module t\nPoint :: struct {\nx: i32\n}\n"
                  "f :: extern fn(p: Point) -> i32\n");
    REQUIRE(param.firstError() ==
            "extern functions cannot take 'Point' by value; pass a pointer instead");

    Checked ret("module t\nPoint :: struct {\nx: i32\n}\n"
                "g :: extern fn() -> Point\n");
    REQUIRE(ret.firstError() == "extern functions cannot return 'Point' by value");

    Checked ptrOk("module t\nPoint :: struct {\nx: i32\n}\n"
                  "h :: extern fn(p: ^Point) -> i32\n");
    REQUIRE_FALSE(ptrOk.diags.hadError());
}

TEST_CASE("sizeof is a usize and checks its operand", "[sema]") {
    REQUIRE(semaError("n: usize = sizeof(i32)") == "");
    REQUIRE(semaError("buf := sizeof(i64) * cast(usize, 8)") == "");

    // The result is a real usize, not a literal, so it does not adapt.
    REQUIRE(semaError("n: i32 = sizeof(i32)") ==
            "initializer: expected 'i32', found 'usize'");

    // The measured type still has to exist.
    REQUIRE(semaError("n := sizeof(Nope)") == "unknown type 'Nope'");
}

TEST_CASE("typo suggestions", "[sema][diagnostics]") {
    // Close enough to be worth guessing.
    REQUIRE(semaError("count := 1\nx := conut") ==
            "undeclared identifier 'conut'; did you mean 'count'?");
    REQUIRE(Checked("module t\nPoint :: struct {\nx: i32\n}\n"
                    "main :: fn() {\np: Pointt\n}\n")
                .firstError() == "unknown type 'Pointt'; did you mean 'Point'?");
    REQUIRE(Checked("module t\nPoint :: struct {\nwidth: i32\n}\n"
                    "main :: fn() {\np := Point{ width: 1 }\nq := p.widht\n}\n")
                .firstError() == "type 'Point' has no field 'widht'; did you mean 'width'?");
    REQUIRE(Checked("module t\nShape :: choice {\nCircle(r: i32)\nEmpty\n}\n"
                    "f :: fn(s: Shape) {\nmatch s {\nCircel(r) -> {\n}\n_ -> {\n}\n}\n}\n")
                .firstError() == "'Circel' is not a case of 'Shape'; did you mean 'Circle'?");

    // Too far apart, or too short to guess meaningfully: no suggestion.
    REQUIRE(semaError("count := 1\nx := zzzzzzzz") == "undeclared identifier 'zzzzzzzz'");
    REQUIRE(Checked("module t\nPoint :: struct {\nx: i32\n}\n"
                    "main :: fn() {\np := Point{ x: 1 }\nq := p.z\n}\n")
                .firstError() == "type 'Point' has no field 'z'");
}

TEST_CASE("diagnostics carry explanatory notes", "[sema][diagnostics]") {
    Checked redecl(wrapped("count := 1\ncount := 2"));
    REQUIRE(redecl.firstError() == "redeclaration of 'count'");
    const Diagnostic& d = redecl.diags.diagnostics()[0];
    REQUIRE(d.notes.size() == 1);
    REQUIRE(d.notes[0].message == "previous declaration of 'count' here");
    REQUIRE(redecl.sm.lineCol(d.notes[0].span.file, d.notes[0].span.begin) == LineCol{3, 1});

    Checked arg("module t\n"
                "scale :: fn(factor: i32) -> i32 {\n"
                "    return factor\n"
                "}\n"
                "main :: fn() {\n"
                "    x := scale(true)\n"
                "}\n");
    REQUIRE(arg.firstError() == "argument 1 to 'scale': expected 'i32', found 'bool'");
    const Diagnostic& argDiag = arg.diags.diagnostics()[0];
    REQUIRE(argDiag.notes.size() == 1);
    REQUIRE(argDiag.notes[0].message == "parameter declared here");
    REQUIRE(arg.sm.text(argDiag.notes[0].span) == "factor");

    Checked dupParam("module t\nf :: fn(a: i32, a: i32) {\n}\n");
    REQUIRE(dupParam.diags.diagnostics()[0].notes.size() == 1);
    REQUIRE(dupParam.diags.diagnostics()[0].notes[0].message == "first declared here");
}

TEST_CASE("typed AST annotations are recorded", "[sema]") {
    Checked c(wrapped("x := 1 + 2\ny := x < 3"));
    REQUIRE_FALSE(c.diags.hadError());
    auto& fn = std::get<ast::FnDecl>(c.unit.decls[0].node);
    const auto& xInit = *std::get<ast::VarDeclStmt>(fn.body->stmts[0].node).decl.init;
    const auto& yInit = *std::get<ast::VarDeclStmt>(fn.body->stmts[1].node).decl.init;
    REQUIRE(sema::typeToString(c.result.exprTypes.at(&xInit)) == "i32");
    REQUIRE(sema::typeToString(c.result.exprTypes.at(&yInit)) == "bool");
}

TEST_CASE("errors suggest a concrete fix", "[sema][diagnostics]") {
    auto help = [](const Checked& c) {
        const auto& diags = c.diags.diagnostics();
        INFO(c.diags.renderAll());
        REQUIRE(diags.size() == 1); // one mistake, one error
        return diags[0].helps.empty() ? std::string{} : diags[0].helps[0];
    };
    auto stmt = [&](const std::string& body) { return help(Checked(wrapped(body))); };

    // Conversions quote the offending expression, and only where the cast exists.
    REQUIRE(stmt("a: i32 = 1\nb: i64 = a") == "convert it explicitly: 'cast(i64, a)'");
    REQUIRE(stmt("a: i32 = 1\nb: i64 = 2\nc := a + b") ==
            "convert one side, for example 'cast(i64, a)'");
    REQUIRE(stmt("a: i32 = 1\nb: f64 = 2\nc := b * a") ==
            "convert one side, for example 'cast(f64, a)'");
    REQUIRE(stmt("a: i32 = 1\nif a {\n}") == "compare it with something: 'a != 0'");
    REQUIRE(stmt("a: i32 = 1\np: ^i32 = a") == "take its address: '&a'");
    REQUIRE(stmt("a: i32 = 1\np := &a\nb: i32 = p") == "dereference it: 'p^'");
    REQUIRE(stmt("a: i32 = true && false") == "convert it explicitly: 'cast(i32, true && false)'");
    REQUIRE(stmt("p: ^i32\nq: bool = p") == ""); // nothing obvious to suggest

    REQUIRE(stmt("a: u8 = 256") == "'u8' holds 0 to 255");
    REQUIRE(stmt("p := cast(^i32, 0)") == "go through usize: 'cast(^i32, cast(usize, 0))'");
    REQUIRE(stmt("a := 1\na := 2") == "to change the existing variable, use '=' instead of ':='");
    REQUIRE(stmt("a = 1") == "to declare a new variable, use ':=' instead of '='");
    REQUIRE(stmt("io.println(1)") ==
            "if 'io' is a module, import it at the top of the file with 'use'");
    REQUIRE(stmt("p := null") == "there is no null literal; write 'cast(^T, cast(usize, 0))'");
    REQUIRE(stmt("x := missing") == "");

    // A cast would not make these operators applicable, so none is offered.
    REQUIRE(stmt("a: i32 = 1\nb: i64 = 2\nc := a && b") == "");
    REQUIRE(stmt("a: i32 = 1\nb: f64 = 2\nc := a % b") == "");
    REQUIRE(stmt("a: i32 = 1\nb: f64 = 2\na %= b") == "");
    REQUIRE(stmt("a: i32 = 1\nb: i64 = 2\nc := a % b") ==
            "convert one side, for example 'cast(i64, a)'");

    REQUIRE(help(Checked("module t\nP :: struct {\nx: i32\n}\n"
                         "f :: fn(p: ^P) -> i32 {\nreturn p.x\n}\n")) ==
            "dereference the pointer first: 'p^.x'");
    REQUIRE(help(Checked("module t\nC :: choice {\nA\nB\nD\n}\n"
                         "f :: fn(c: C) {\nmatch c {\nB -> {\n}\n}\n}\n")) ==
            "add arms for 'A' and 'D', or a '_' arm for the rest");
}

TEST_CASE("type names from other languages map to Anvil's", "[sema][diagnostics]") {
    REQUIRE(semaError("x: int") == "unknown type 'int'; did you mean 'i32'?");
    REQUIRE(semaError("x: string") == "unknown type 'string'; did you mean 'str'?");
    REQUIRE(semaError("x: uint8_t") == "unknown type 'uint8_t'; did you mean 'u8'?");
    REQUIRE(semaError("x: usiz") == "unknown type 'usiz'; did you mean 'usize'?");
}

TEST_CASE("a duplicate parameter is one error", "[sema][diagnostics]") {
    Checked c("module t\nf :: fn(a: i32, a: i32) {\n}\n");
    INFO(c.diags.renderAll());
    REQUIRE(c.diags.errorCount() == 1);
}

TEST_CASE("a wrong argument count points at the function", "[sema][diagnostics]") {
    Checked c("module t\nf :: fn(a: i32) {\n}\nmain :: fn() {\nf()\n}\n");
    REQUIRE(c.firstError() == "function 'f' takes 1 argument(s), 0 given");
    REQUIRE(c.diags.diagnostics()[0].notes.size() == 1);
    REQUIRE(c.diags.diagnostics()[0].notes[0].message == "'f' is declared here");
}
