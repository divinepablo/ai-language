#include "catch_amalgamated.hpp"

#include "anvil/ast/print.hpp"
#include "anvil/parser/parser.hpp"

#include <string>
#include <variant>

using namespace anvil;

namespace {

struct Parsed {
    SourceManager sm;
    DiagnosticEngine diags{sm};
    FileID file;
    ast::SourceFile unit;

    explicit Parsed(std::string src) {
        file = sm.addFile("test.anv", std::move(src));
        Parser parser(sm, file, diags);
        unit = parser.parseFile();
    }
};

/// Parses one statement inside a wrapper function and pretty-prints it.
std::string stmtSexpr(const std::string& stmt) {
    Parsed p("module t\nmain :: fn() {\n" + stmt + "\n}\n");
    INFO("diagnostics:\n" << p.diags.renderAll());
    REQUIRE_FALSE(p.diags.hadError());
    REQUIRE(p.unit.decls.size() == 1);
    REQUIRE(std::holds_alternative<ast::FnDecl>(p.unit.decls[0].node));
    auto& fn = std::get<ast::FnDecl>(p.unit.decls[0].node);
    REQUIRE(fn.body.has_value());
    REQUIRE(fn.body->stmts.size() == 1);
    return ast::print(fn.body->stmts[0]);
}

} // namespace

TEST_CASE("pub marks the declaration it stands in front of", "[parser]") {
    Parsed p("module t\npub f :: fn() {\n}\ng :: 1\npub x: i32\npub pub :: 2\npub :: 3\n");
    INFO("diagnostics:\n" << p.diags.renderAll());
    REQUIRE_FALSE(p.diags.hadError());
    REQUIRE(p.unit.decls.size() == 5);
    REQUIRE(ast::print(p.unit.decls[1]) == "(const g (int 1))");
    REQUIRE(ast::print(p.unit.decls[2]) == "(pub (global x (prim i32) _))");
    REQUIRE(ast::print(p.unit.decls[3]) == "(pub (const pub (int 2)))");
    REQUIRE(ast::print(p.unit.decls[4]) == "(const pub (int 3))");
    REQUIRE(p.sm.text(p.unit.decls[0].span) == "pub f :: fn() {\n}");
}

// ---------------------------------------------------------------------------
// Expression precedence and shape
// ---------------------------------------------------------------------------

TEST_CASE("multiplication binds tighter than addition", "[parser]") {
    REQUIRE(stmtSexpr("x := 1 + 2 * 3") ==
            "(var x _ (bin add (int 1) (bin mul (int 2) (int 3))))");
}

TEST_CASE("binary operators are left associative", "[parser]") {
    REQUIRE(stmtSexpr("x := a - b - c") ==
            "(var x _ (bin sub (bin sub (ident a) (ident b)) (ident c)))");
    REQUIRE(stmtSexpr("x := a < b == c > d") ==
            "(var x _ (bin gt (bin eq (bin lt (ident a) (ident b)) (ident c)) (ident d)))");
}

TEST_CASE("logical or is looser than and", "[parser]") {
    REQUIRE(stmtSexpr("x := a || b && c") ==
            "(var x _ (bin logor (ident a) (bin logand (ident b) (ident c))))");
}

TEST_CASE("bitwise precedence: or, xor, and", "[parser]") {
    REQUIRE(stmtSexpr("x := a | b ~ c & d") ==
            "(var x _ (bin bitor (ident a) (bin bitxor (ident b) (bin bitand (ident c) "
            "(ident d)))))");
}

TEST_CASE("shifts bind looser than arithmetic", "[parser]") {
    REQUIRE(stmtSexpr("x := a + b << c") ==
            "(var x _ (bin shl (bin add (ident a) (ident b)) (ident c)))");
}

TEST_CASE("unary operators", "[parser]") {
    REQUIRE(stmtSexpr("x := !a && b") ==
            "(var x _ (bin logand (un not (ident a)) (ident b)))");
    REQUIRE(stmtSexpr("x := -p^") == "(var x _ (un neg (deref (ident p))))");
    REQUIRE(stmtSexpr("x := &v.next") == "(var x _ (un addrof (field (ident v) next)))");
    REQUIRE(stmtSexpr("x := ~mask") == "(var x _ (un bitnot (ident mask)))");
}

TEST_CASE("postfix chains", "[parser]") {
    REQUIRE(stmtSexpr("x := p^.next^.value") ==
            "(var x _ (field (deref (field (deref (ident p)) next)) value))");
    REQUIRE(stmtSexpr("x := a.b(c)[d]^") ==
            "(var x _ (deref (index (call (field (ident a) b) (ident c)) (ident d))))");
}

TEST_CASE("cast expressions", "[parser]") {
    REQUIRE(stmtSexpr("x := cast(^u8, p)") == "(var x _ (cast (ptr (prim u8)) (ident p)))");
    REQUIRE(stmtSexpr("y := cast(i64, 1 + 2)") ==
            "(var y _ (cast (prim i64) (bin add (int 1) (int 2))))");
    REQUIRE(stmtSexpr("z := cast(f64, n) * 0.5") ==
            "(var z _ (bin mul (cast (prim f64) (ident n)) (float 0.5)))");
}

TEST_CASE("sizeof expressions", "[parser]") {
    REQUIRE(stmtSexpr("n := sizeof(i32)") == "(var n _ (sizeof (prim i32)))");
    REQUIRE(stmtSexpr("n := sizeof(Point)") == "(var n _ (sizeof (named Point)))");
    REQUIRE(stmtSexpr("n := sizeof(^Node)") == "(var n _ (sizeof (ptr (named Node))))");
    REQUIRE(stmtSexpr("n := sizeof([4]i32) * 2") ==
            "(var n _ (bin mul (sizeof (array (int 4) (prim i32))) (int 2)))");
}

TEST_CASE("parentheses override precedence", "[parser]") {
    REQUIRE(stmtSexpr("x := (a + b) * c") ==
            "(var x _ (bin mul (bin add (ident a) (ident b)) (ident c)))");
}

TEST_CASE("literal expressions", "[parser]") {
    REQUIRE(stmtSexpr("x := 3.14") == "(var x _ (float 3.14))");
    REQUIRE(stmtSexpr("s := \"a\\nb\"") == "(var s _ (str \"a\\nb\"))");
    REQUIRE(stmtSexpr("c := 'A'") == "(var c _ (char 65))");
    REQUIRE(stmtSexpr("b := true") == "(var b _ (bool true))");
    REQUIRE(stmtSexpr("u := 0xFF") == "(var u _ (int 255))");
}

TEST_CASE("call argument shapes", "[parser]") {
    REQUIRE(stmtSexpr("f()") == "(expr (call (ident f)))");
    REQUIRE(stmtSexpr("f(a, 2 + 3,)") ==
            "(expr (call (ident f) (ident a) (bin add (int 2) (int 3))))");
}

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

TEST_CASE("variable declarations with types", "[parser]") {
    REQUIRE(stmtSexpr("x: i32") == "(var x (prim i32) _)");
    REQUIRE(stmtSexpr("x: i32 = 5") == "(var x (prim i32) (int 5))");
    REQUIRE(stmtSexpr("p: ^^Node") == "(var p (ptr (ptr (named Node))) _)");
    REQUIRE(stmtSexpr("buf: [64]u8") == "(var buf (array (int 64) (prim u8)) _)");
    REQUIRE(stmtSexpr("s: []u8") == "(var s (slice (prim u8)) _)");
    REQUIRE(stmtSexpr("m: [N]bool") == "(var m (array (ident N) (prim bool)) _)");
    REQUIRE(stmtSexpr("cb: fn(i32, i32) -> i32") ==
            "(var cb (fnty ((prim i32) (prim i32)) (prim i32)) _)");
    REQUIRE(stmtSexpr("cb: fn()") == "(var cb (fnty () _) _)");
    REQUIRE(stmtSexpr("r: io.Reader") == "(var r (named io.Reader) _)");
    REQUIRE(stmtSexpr("s: str") == "(var s (named str) _)");
    REQUIRE(stmtSexpr("grid: [4][4]f64") ==
            "(var grid (array (int 4) (array (int 4) (prim f64))) _)");
}

// ---------------------------------------------------------------------------
// Statements
// ---------------------------------------------------------------------------

TEST_CASE("assignments", "[parser]") {
    REQUIRE(stmtSexpr("x = 5") == "(assign = (ident x) (int 5))");
    REQUIRE(stmtSexpr("x += 1") == "(assign += (ident x) (int 1))");
    REQUIRE(stmtSexpr("a[i] = v") == "(assign = (index (ident a) (ident i)) (ident v))");
    REQUIRE(stmtSexpr("p^.x <<= 2") ==
            "(assign <<= (field (deref (ident p)) x) (int 2))");
}

TEST_CASE("struct literals", "[parser]") {
    REQUIRE(stmtSexpr("p := Point{ x: 1, y: 2 }") ==
            "(var p _ (structlit Point (x (int 1)) (y (int 2))))");
    REQUIRE(stmtSexpr("p := Point{}") == "(var p _ (structlit Point))");
    REQUIRE(stmtSexpr("p := Point{ x: 1, }") == "(var p _ (structlit Point (x (int 1))))");
    REQUIRE(stmtSexpr("p := Point{\nx: 1\ny: 2\n}") ==
            "(var p _ (structlit Point (x (int 1)) (y (int 2))))");
}

TEST_CASE("if / else if / else", "[parser]") {
    REQUIRE(stmtSexpr("if a < b {\nreturn a\n} else if b < c {\nreturn b\n} else {\nreturn c\n}") ==
            "(if (bin lt (ident a) (ident b))\n"
            "  (block\n"
            "    (return (ident a)))\n"
            "  (if (bin lt (ident b) (ident c))\n"
            "    (block\n"
            "      (return (ident b)))\n"
            "    (block\n"
            "      (return (ident c)))))");
}

TEST_CASE("while with break and continue", "[parser]") {
    REQUIRE(stmtSexpr("while i < 10 {\ni += 1\nif i == 5 {\ncontinue\n}\nbreak\n}") ==
            "(while (bin lt (ident i) (int 10))\n"
            "  (block\n"
            "    (assign += (ident i) (int 1))\n"
            "    (if (bin eq (ident i) (int 5))\n"
            "      (block\n"
            "        (continue)))\n"
            "    (break)))");
}

TEST_CASE("for over a range", "[parser]") {
    REQUIRE(stmtSexpr("for i in 0..n {\nsum += i\n}") ==
            "(for i (int 0) (ident n)\n"
            "  (block\n"
            "    (assign += (ident sum) (ident i))))");
}

TEST_CASE("match with every pattern form", "[parser]") {
    REQUIRE(stmtSexpr("match s {\n_ -> { r = 0 }\n3 -> { r = 1 }\nCircle(rad) -> { r = 2 }\n"
                      "Empty -> { r = 3 }\n}") ==
            "(match (ident s)\n"
            "  (arm (pat _)\n"
            "    (block\n"
            "      (assign = (ident r) (int 0))))\n"
            "  (arm (pat int 3)\n"
            "    (block\n"
            "      (assign = (ident r) (int 1))))\n"
            "  (arm (pat case Circle (rad))\n"
            "    (block\n"
            "      (assign = (ident r) (int 2))))\n"
            "  (arm (pat case Empty)\n"
            "    (block\n"
            "      (assign = (ident r) (int 3)))))");
}

TEST_CASE("return with and without value", "[parser]") {
    REQUIRE(stmtSexpr("return 1 + 2") == "(return (bin add (int 1) (int 2)))");
    REQUIRE(stmtSexpr("return") == "(return)");
}

TEST_CASE("empty statement lines collapse", "[parser]") {
    REQUIRE(stmtSexpr("\n\nx := 1\n\n") == "(var x _ (int 1))");
}

// ---------------------------------------------------------------------------
// Whole-file declarations
// ---------------------------------------------------------------------------

TEST_CASE("geometry end-to-end pretty-print", "[parser]") {
    Parsed p("module geometry\n"
             "\n"
             "use std.io\n"
             "\n"
             "Point :: struct {\n"
             "    x: i32\n"
             "    y: i32\n"
             "}\n"
             "\n"
             "distance_sq :: fn(a: Point, b: Point) -> i32 {\n"
             "    dx := a.x - b.x\n"
             "    dy := a.y - b.y\n"
             "    return dx * dx + dy * dy\n"
             "}\n"
             "\n"
             "main :: fn() -> i32 {\n"
             "    origin := Point{ x: 0, y: 0 }\n"
             "    p := Point{ x: 3, y: 4 }\n"
             "    io.print_i32(distance_sq(origin, p))\n"
             "    return 0\n"
             "}\n");
    INFO("diagnostics:\n" << p.diags.renderAll());
    REQUIRE_FALSE(p.diags.hadError());
    REQUIRE(ast::print(p.unit) ==
            "(file (module geometry)\n"
            "  (use std.io)\n"
            "  (struct Point\n"
            "    (field x (prim i32))\n"
            "    (field y (prim i32)))\n"
            "  (fn distance_sq ((a (named Point)) (b (named Point))) (prim i32)\n"
            "    (block\n"
            "      (var dx _ (bin sub (field (ident a) x) (field (ident b) x)))\n"
            "      (var dy _ (bin sub (field (ident a) y) (field (ident b) y)))\n"
            "      (return (bin add (bin mul (ident dx) (ident dx)) (bin mul (ident dy) "
            "(ident dy))))))\n"
            "  (fn main () (prim i32)\n"
            "    (block\n"
            "      (var origin _ (structlit Point (x (int 0)) (y (int 0))))\n"
            "      (var p _ (structlit Point (x (int 3)) (y (int 4))))\n"
            "      (expr (call (field (ident io) print_i32) (call (ident distance_sq) "
            "(ident origin) (ident p))))\n"
            "      (return (int 0)))))");
}

TEST_CASE("constants, globals, extern fns, and choices", "[parser]") {
    Parsed p("module decls\n"
             "MAX :: 64\n"
             "counter: i32 = 0\n"
             "flags := true\n"
             "puts :: extern fn(s: ^u8) -> i32\n"
             "Shape :: choice {\n"
             "    Circle(radius: f32)\n"
             "    Rect(w: f32, h: f32)\n"
             "    Empty\n"
             "}\n");
    INFO("diagnostics:\n" << p.diags.renderAll());
    REQUIRE_FALSE(p.diags.hadError());
    REQUIRE(ast::print(p.unit) == "(file (module decls)\n"
                                  "  (const MAX (int 64))\n"
                                  "  (global counter (prim i32) (int 0))\n"
                                  "  (global flags _ (bool true))\n"
                                  "  (extern-fn puts ((s (ptr (prim u8)))) (prim i32))\n"
                                  "  (choice Shape\n"
                                  "    (case Circle (radius (prim f32)))\n"
                                  "    (case Rect (w (prim f32)) (h (prim f32)))\n"
                                  "    (case Empty)))");
}

TEST_CASE("struct literal allowed in condition only when parenthesized", "[parser]") {
    Parsed ok("module t\nmain :: fn() {\nif p == (Point{ x: 0 }) {\nreturn\n}\n}\n");
    INFO("diagnostics:\n" << ok.diags.renderAll());
    REQUIRE_FALSE(ok.diags.hadError());

    Parsed bad("module t\nmain :: fn() {\nif p == Point{ x: 0 } {\nreturn\n}\n}\n");
    REQUIRE(bad.diags.hadError());
}

TEST_CASE("node spans cover their source text", "[parser]") {
    Parsed p("module t\nmain :: fn() {\nx := 1 + 2\n}\n");
    REQUIRE_FALSE(p.diags.hadError());
    auto& fn = std::get<ast::FnDecl>(p.unit.decls[0].node);
    const ast::Stmt& stmt = fn.body->stmts[0];
    REQUIRE(p.sm.text(stmt.span) == "x := 1 + 2");
    auto& var = std::get<ast::VarDeclStmt>(stmt.node);
    REQUIRE(var.decl.init.has_value());
    REQUIRE(p.sm.text(var.decl.init->span) == "1 + 2");
}

// ---------------------------------------------------------------------------
// Negative tests: located diagnostics + recovery
// ---------------------------------------------------------------------------

TEST_CASE("missing closing paren in a call", "[parser]") {
    Parsed p("module t\nmain :: fn() {\nf(1, 2\n}\n");
    REQUIRE(p.diags.errorCount() == 1);
    REQUIRE(p.diags.diagnostics()[0].message ==
            "expected ')' after arguments, found end of statement");
}

TEST_CASE("two independent errors in one file are both reported", "[parser]") {
    Parsed p("module t\n"
             "main :: fn() {\n"
             "x: = 1\n"
             "y := return\n"
             "z := 3\n"
             "}\n");
    REQUIRE(p.diags.errorCount() == 2);
    const auto& diags = p.diags.diagnostics();
    REQUIRE(diags[0].message == "expected a type, found '='");
    REQUIRE(p.sm.lineCol(diags[0].span.file, diags[0].span.begin) == LineCol{3, 4});
    REQUIRE(diags[1].message == "expected expression, found 'return'");
    REQUIRE(p.sm.lineCol(diags[1].span.file, diags[1].span.begin) == LineCol{4, 6});

    // Recovery: the good statement after both errors still parsed.
    auto& fn = std::get<ast::FnDecl>(p.unit.decls[0].node);
    REQUIRE(fn.body->stmts.size() >= 2); // y := <error placeholder> and z := 3
}

TEST_CASE("C-style function syntax gets the name-first hint", "[parser]") {
    Parsed p("module t\nfn main() {\n}\n");
    REQUIRE(p.diags.hadError());
    REQUIRE(p.diags.diagnostics()[0].message ==
            "declarations are name-first in Anvil: 'name :: fn ...'");
}

TEST_CASE("unclosed block is reported", "[parser]") {
    Parsed p("module t\nmain :: fn() {\nx := 1\n");
    REQUIRE(p.diags.hadError());
    bool found = false;
    for (const auto& d : p.diags.diagnostics())
        if (d.message.find("unclosed block") != std::string::npos)
            found = true;
    REQUIRE(found);
}

TEST_CASE("local constant declarations are rejected with guidance", "[parser]") {
    Parsed p("module t\nmain :: fn() {\nK :: 5\n}\n");
    REQUIRE(p.diags.errorCount() == 1);
    REQUIRE(p.diags.diagnostics()[0].message ==
            "constant declarations ('name :: value') are only allowed at the top level");
}

TEST_CASE("else on its own line gets a targeted diagnostic", "[parser]") {
    Parsed p("module t\nmain :: fn() {\nif x {\n}\nelse {\n}\n}\n");
    REQUIRE(p.diags.hadError());
    REQUIRE(p.diags.diagnostics()[0].message ==
            "'else' must sit on the same line as the preceding '}'");
}

TEST_CASE("use after declarations is an error but still recorded", "[parser]") {
    Parsed p("module t\nK :: 1\nuse std.io\n");
    REQUIRE(p.diags.errorCount() == 1);
    REQUIRE(p.diags.diagnostics()[0].message ==
            "use declarations must appear before other declarations");
    REQUIRE(p.unit.uses.size() == 1);
}

TEST_CASE("missing module header is reported and parsing continues", "[parser]") {
    Parsed p("K :: 5\n");
    REQUIRE(p.diags.errorCount() == 1);
    REQUIRE(p.diags.diagnostics()[0].message ==
            "expected 'module' declaration at start of file");
    REQUIRE(p.unit.moduleName.empty());
    REQUIRE(p.unit.decls.size() == 1);
}

TEST_CASE("missing type after colon", "[parser]") {
    Parsed p("module t\nmain :: fn() {\nx: = 5\n}\n");
    REQUIRE(p.diags.errorCount() == 1);
    REQUIRE(p.diags.diagnostics()[0].message == "expected a type, found '='");
}

// ---------------------------------------------------------------------------
// One mistake, one targeted error
// ---------------------------------------------------------------------------

namespace {

/// "E0106 3:6 <message> | <help>" for a file with exactly one error; otherwise
/// a dump of all of them, so a failing comparison shows the cascade.
std::string soleError(const std::string& src) {
    Parsed p(src);
    if (p.diags.errorCount() != 1)
        return p.diags.renderAll();
    const Diagnostic& d = p.diags.diagnostics()[0];
    LineCol pos = p.sm.lineCol(d.span.file, d.span.begin);
    return codeName(*d.code) + " " + std::to_string(pos.line) + ":" + std::to_string(pos.col) +
           " " + d.message + (d.helps.empty() ? "" : " | " + d.helps[0]);
}

std::string soleStmtError(const std::string& body) {
    return soleError("module t\nmain :: fn() {\n" + body + "\n}\nafter :: fn() {\n}\n");
}

} // namespace

TEST_CASE("a missing brace is blamed on the block that lacks it", "[parser]") {
    // The function's own '}' closes the while; indentation gives it away.
    REQUIRE(soleError("module t\n"
                      "f :: fn() {\n"
                      "    while x {\n"
                      "        y()\n"
                      "}\n"
                      "\n"
                      "g :: fn() {\n"
                      "}\n") == "E0101 3:13 unclosed block; expected a matching '}'");
    // No '}' at all before the next declaration.
    REQUIRE(soleError("module t\nf :: fn() {\n    y()\n\ng :: fn() {\n}\n") ==
            "E0101 2:11 unclosed block; expected a matching '}'");
    REQUIRE(soleError("module t\nP :: struct {\n    x: i32\n\ng :: fn() {\n}\n") ==
            "E0101 2:13 unclosed struct; expected a matching '}'");
    REQUIRE(soleError("module t\nC :: choice {\n    A\n\ng :: fn() {\n}\n") ==
            "E0101 2:13 unclosed choice; expected a matching '}'");
    // Unindented code is legal, so a mismatch alone is not an error.
    REQUIRE_FALSE(Parsed("module t\nf :: fn() {\n    if x {\n}\n}\n").diags.hadError());
}

TEST_CASE("syntax from other languages gets the Anvil spelling", "[parser]") {
    REQUIRE(soleStmtError("x++") == "E0106 3:2 Anvil has no '++' operator | write 'x += 1'");
    REQUIRE(soleStmtError("x--") == "E0106 3:2 Anvil has no '--' operator | write 'x -= 1'");
    REQUIRE(soleStmtError("x--\ny := 1") ==
            "E0106 3:2 Anvil has no '--' operator | write 'x -= 1'");
    REQUIRE(soleStmtError("x := a and b") == "E0106 3:8 'and' is not an Anvil operator | use '&&'");
    REQUIRE(soleStmtError("x := *p") ==
            "E0106 3:6 dereference is written after the pointer, not before | write 'p^'");
    REQUIRE(soleStmtError("x := p->y") ==
            "E0106 3:7 Anvil has no '->' member access | dereference, then use '.': 'p^.y'");
    REQUIRE(soleStmtError("x: *i32") ==
            "E0106 3:4 pointer types are written with '^' | write '^i32'");
    REQUIRE(soleStmtError("x: i32*") ==
            "E0106 3:4 '^' comes before the type in a pointer type | write '^i32'");
    REQUIRE(soleStmtError("x: i32[4]") ==
            "E0106 3:4 the size comes before the element type in an array type | write '[4]i32'");
    REQUIRE(soleStmtError("if x = 1 {\n}") ==
            "E0106 3:6 expected '{', found '=' | '=' assigns; use '==' to compare");
    REQUIRE(soleStmtError("if (x = 1) {\n}") ==
            "E0106 3:7 expected ')', found '=' | '=' assigns; use '==' to compare");
    REQUIRE(soleStmtError("for (int i = 0; i < n; i++) {\n}") ==
            "E0106 3:5 'for' takes a range, without parentheses | write 'for i in 0..n { ... }', "
            "or use 'while' for other loops");
    REQUIRE(soleStmtError("if x {\n} elif y {\n}") ==
            "E0106 4:3 'elif' is not an Anvil keyword | write 'else if'");
}

TEST_CASE("declarations written type-first or with a keyword", "[parser]") {
    REQUIRE(soleStmtError("let x = 1") ==
            "E0103 3:1 variables are declared without 'let' | write 'x := ...'");
    REQUIRE(soleStmtError("int x = 1") ==
            "E0103 3:1 the name comes before the type in a declaration | write 'x: int'");
    REQUIRE(soleStmtError("i32 x") ==
            "E0103 3:1 the name comes before the type in a declaration | write 'x: i32'");
    REQUIRE(soleError("module t\nfn main() {\n    x := 1\n    return\n}\n") ==
            "E0103 2:1 declarations are name-first in Anvil: 'name :: fn ...' | "
            "write 'main :: fn ...'");
    REQUIRE(soleStmtError("g :: fn() {\n}") ==
            "E0105 3:1 functions and types can only be declared at the top level | "
            "move 'g' out of this function");
}

TEST_CASE("braces on their own line", "[parser]") {
    REQUIRE(soleError("module t\nmain :: fn() -> i32\n{\n    return 0\n}\n") ==
            "E0102 3:1 '{' must sit on the same line as what it opens | "
            "move it to the end of the line above");
    REQUIRE(soleStmtError("if x {\n}\nelse {\n}") ==
            "E0102 5:1 'else' must sit on the same line as the preceding '}' | "
            "write '} else {' on one line");
}

TEST_CASE("look-alikes of foreign syntax stay valid", "[parser]") {
    REQUIRE(stmtSexpr("x := a --b") == "(var x _ (bin sub (ident a) (un neg (ident b))))");
    REQUIRE_FALSE(Parsed("module t\nmain :: fn() {\nx := a--\nb\n}\n").diags.hadError());
}
