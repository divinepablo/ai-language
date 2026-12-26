#include "catch_amalgamated.hpp"

#include "anvil/mir/lower.hpp"
#include "anvil/mir/parse.hpp"
#include "anvil/mir/print.hpp"
#include "anvil/parser/parser.hpp"
#include "anvil/sema/sema.hpp"

#include <string>

using namespace anvil;

namespace {

struct Lowered {
    SourceManager sm;
    DiagnosticEngine diags{sm};
    FileID file;
    ast::SourceFile unit;
    sema::SemaResult checked;
    mir::Module module;

    explicit Lowered(std::string src) {
        file = sm.addFile("test.anv", std::move(src));
        Parser parser(sm, file, diags);
        unit = parser.parseFile();
        REQUIRE_FALSE(diags.hadError());
        sema::Sema sema(sm, diags);
        checked = sema.analyze(unit);
        REQUIRE_FALSE(diags.hadError());
        module = mir::lower(unit, checked, diags);
    }

    std::string firstError() const {
        for (const Diagnostic& d : diags.diagnostics())
            if (d.severity == Severity::Error)
                return d.message;
        return "";
    }
};

/// Lowers a function body and returns its MIR text.
std::string mirOf(const std::string& body, const std::string& signature = "fn() -> i32") {
    Lowered lowered("module t\nmain :: " + signature + " {\n" + body + "\n}\n");
    INFO(lowered.diags.renderAll());
    REQUIRE_FALSE(lowered.diags.hadError());
    REQUIRE(lowered.module.functions.size() == 1);
    return mir::print(lowered.module.functions[0]);
}

} // namespace

TEST_CASE("arithmetic lowers to three-address MIR", "[mir]") {
    REQUIRE(mirOf("return 1 + 2 * 3") == "fn @main() -> i32 {\n"
                                         "b0:\n"
                                         "  v1 = const.i32 1\n"
                                         "  v2 = const.i32 2\n"
                                         "  v3 = const.i32 3\n"
                                         "  v4 = imul.i32 v2, v3\n"
                                         "  v5 = iadd.i32 v1, v4\n"
                                         "  ret v5\n"
                                         "}\n");
}

TEST_CASE("locals become zero-initialized slots", "[mir]") {
    REQUIRE(mirOf("x: i32\nreturn x") == "fn @main() -> i32 {\n"
                                         "  slot %0: i32 ; x\n"
                                         "b0:\n"
                                         "  v1 = slotaddr %0\n"
                                         "  v2 = load.i32 v1\n"
                                         "  ret v2\n"
                                         "}\n");
}

TEST_CASE("signed and unsigned division pick different opcodes", "[mir]") {
    REQUIRE(mirOf("a: i32 = 9\nb: i32 = 2\nreturn a / b").find("sdiv.i32") != std::string::npos);
    REQUIRE(mirOf("a: u32 = 9\nb: u32 = 2\nc := a / b\nreturn 0").find("udiv.u32") !=
            std::string::npos);
}

TEST_CASE("signed and unsigned comparisons pick different predicates", "[mir]") {
    REQUIRE(mirOf("a: i32 = 1\nb := a < 2\nreturn 0").find("icmp.slt") != std::string::npos);
    REQUIRE(mirOf("a: u32 = 1\nb := a < 2\nreturn 0").find("icmp.ult") != std::string::npos);
}

TEST_CASE("float arithmetic uses float opcodes", "[mir]") {
    std::string text = mirOf("a: f64 = 1.5\nb := a * 2.0\nc := -b\nreturn 0");
    REQUIRE(text.find("fmul.f64") != std::string::npos);
    REQUIRE(text.find("fneg.f64") != std::string::npos);
}

TEST_CASE("float constants print as many digits as their value needs", "[mir]") {
    auto constant = [](const std::string& literal) {
        std::string text = mirOf("x := " + literal + "\nreturn 0");
        std::string marker = "fconst.f64 ";
        size_t begin = text.find(marker);
        REQUIRE(begin != std::string::npos);
        begin += marker.size();
        return text.substr(begin, text.find('\n', begin) - begin);
    };
    REQUIRE(constant("2.0") == "2");
    REQUIRE(constant("0.1") == "0.1");
    REQUIRE(constant("1000000.0") == "1e+06");
    REQUIRE(constant("1.23456789") == "1.23456789");
    REQUIRE(constant("3.141592653589793") == "3.141592653589793");
    REQUIRE(constant("0.30000000000000004") == "0.30000000000000004");
}

TEST_CASE("if/else produces a diamond", "[mir]") {
    REQUIRE(mirOf("if true {\nreturn 1\n} else {\nreturn 2\n}") ==
            "fn @main() -> i32 {\n"
            "b0:\n"
            "  v1 = const.bool 1\n"
            "  condbr v1, b1, b2\n"
            "b1:\n"
            "  v2 = const.i32 1\n"
            "  ret v2\n"
            "b2:\n"
            "  v3 = const.i32 2\n"
            "  ret v3\n"
            "}\n");
}

TEST_CASE("unreachable blocks are pruned", "[mir]") {
    // Both arms return, so the merge block is unreachable and must not survive.
    std::string text = mirOf("if true {\nreturn 1\n} else {\nreturn 2\n}");
    REQUIRE(text.find("unreachable") == std::string::npos);
    REQUIRE(text.find("b3:") == std::string::npos);
}

TEST_CASE("while loops back-edge to the condition block", "[mir]") {
    std::string text = mirOf("i := 0\nwhile i < 3 {\ni += 1\n}\nreturn i");
    REQUIRE(text.find("icmp.slt") != std::string::npos);
    REQUIRE(text.find("condbr") != std::string::npos);
    REQUIRE(text.find("iadd.i32") != std::string::npos);
}

TEST_CASE("for loops evaluate the bound once, before the loop", "[mir]") {
    std::string text = mirOf("total := 0\nfor i in 0..10 {\ntotal += i\n}\nreturn total");
    // The bound constant is materialized in the entry block, not the condition
    // block, so it is computed a single time.
    size_t boundPos = text.find("const.i32 10");
    size_t firstBlockAfterEntry = text.find("b1:");
    REQUIRE(boundPos != std::string::npos);
    REQUIRE(boundPos < firstBlockAfterEntry);
}

TEST_CASE("break and continue target the right blocks", "[mir]") {
    std::string text =
        mirOf("i := 0\nwhile true {\ni += 1\nif i > 2 {\nbreak\n}\ncontinue\n}\nreturn i");
    REQUIRE(text.find("br b") != std::string::npos);
    REQUIRE_FALSE(text.empty());
}

TEST_CASE("short-circuit operators branch around the right operand", "[mir]") {
    std::string andText = mirOf("a := true\nb := a && false\nreturn 0");
    REQUIRE(andText.find("and.tmp") != std::string::npos);
    REQUIRE(andText.find("condbr") != std::string::npos);

    std::string orText = mirOf("a := true\nb := a || false\nreturn 0");
    REQUIRE(orText.find("or.tmp") != std::string::npos);
}

TEST_CASE("pointer arithmetic and dereference", "[mir]") {
    std::string text = mirOf("x: i32 = 5\np := &x\nq := p + 1\nreturn q^");
    REQUIRE(text.find("ptradd") != std::string::npos);
    REQUIRE(text.find("load.i32") != std::string::npos);
}

TEST_CASE("indexing a pointer lowers to ptradd + load", "[mir]") {
    std::string text = mirOf("x: i32 = 5\np := &x\nreturn p[0]");
    REQUIRE(text.find("ptradd") != std::string::npos);
}

TEST_CASE("direct and indirect calls", "[mir]") {
    Lowered lowered("module t\n"
                    "add :: fn(a: i32, b: i32) -> i32 {\n"
                    "    return a + b\n"
                    "}\n"
                    "main :: fn() -> i32 {\n"
                    "    direct := add(1, 2)\n"
                    "    indirect := add\n"
                    "    return indirect(3, 4)\n"
                    "}\n");
    INFO(lowered.diags.renderAll());
    REQUIRE_FALSE(lowered.diags.hadError());
    std::string text = mir::print(lowered.module);
    REQUIRE(text.find("call @t.add(") != std::string::npos);
    REQUIRE(text.find("fnaddr @t.add") != std::string::npos);
    REQUIRE(text.find("calli ") != std::string::npos);
}

TEST_CASE("extern functions declare without a body", "[mir]") {
    Lowered lowered("module t\n"
                    "puts :: extern fn(s: ^u8) -> i32\n"
                    "main :: fn() -> i32 {\n"
                    "    puts(\"hi\")\n"
                    "    return 0\n"
                    "}\n");
    REQUIRE_FALSE(lowered.diags.hadError());
    std::string text = mir::print(lowered.module);
    REQUIRE(text.find("extern fn @puts(^u8) -> i32\n") != std::string::npos);
    REQUIRE(text.find("str s0 = \"hi\"") != std::string::npos);
    REQUIRE(text.find("v1 = str s0") != std::string::npos);
}

TEST_CASE("casts carry their kind", "[mir]") {
    REQUIRE(mirOf("a: i32 = 1\nb := cast(i64, a)\nreturn 0").find("cast.int.i64") !=
            std::string::npos);
    REQUIRE(mirOf("a: i32 = 1\nb := cast(f64, a)\nreturn 0").find("cast.sitofp.f64") !=
            std::string::npos);
    REQUIRE(mirOf("a: u32 = 1\nb := cast(f64, a)\nreturn 0").find("cast.uitofp.f64") !=
            std::string::npos);
    REQUIRE(mirOf("a: f64 = 1.0\nb := cast(i32, a)\nreturn 0").find("cast.fptosi.i32") !=
            std::string::npos);
    REQUIRE(mirOf("a: f32 = 1.0\nb := cast(f64, a)\nreturn 0").find("cast.fpext.f64") !=
            std::string::npos);
    REQUIRE(mirOf("x: i32 = 1\np := &x\nn := cast(usize, p)\nreturn 0")
                .find("cast.ptrtoint.usize") != std::string::npos);
}

TEST_CASE("sizeof stays symbolic in MIR", "[mir]") {
    // MIR is target-independent, so the size must NOT be folded here; the
    // backend resolves it from the chosen target's data layout (D-0021).
    std::string text = mirOf("n := sizeof(i32)\nm := sizeof(^u8)\nreturn 0");
    REQUIRE(text.find("sizeof i32") != std::string::npos);
    REQUIRE(text.find("sizeof ^u8") != std::string::npos);
}

TEST_CASE("globals and constants", "[mir]") {
    Lowered lowered("module t\n"
                    "LIMIT :: 64\n"
                    "counter: i32 = 7\n"
                    "main :: fn() -> i32 {\n"
                    "    counter += LIMIT\n"
                    "    return counter\n"
                    "}\n");
    REQUIRE_FALSE(lowered.diags.hadError());
    std::string text = mir::print(lowered.module);
    // Globals carry module-qualified link names ("t.counter") for uniqueness
    // across a whole-program compile (D-0018).
    REQUIRE(text.find("global @t.counter: i32 = 7") != std::string::npos);
    REQUIRE(text.find("globaladdr @t.counter") != std::string::npos);
    // Constants are compile-time and never become globals.
    REQUIRE(text.find("global @t.LIMIT") == std::string::npos);
    REQUIRE(text.find("const.i32 64") != std::string::npos);
}

TEST_CASE("void functions end with a plain ret", "[mir]") {
    REQUIRE(mirOf("x := 1", "fn()") == "fn @main() {\n"
                                       "  slot %0: i32 ; x\n"
                                       "b0:\n"
                                       "  v1 = const.i32 1\n"
                                       "  v2 = slotaddr %0\n"
                                       "  store v2, v1\n"
                                       "  ret\n"
                                       "}\n");
}

TEST_CASE("struct literals lower to zero + field stores", "[mir]") {
    Lowered lowered("module t\n"
                    "Point :: struct {\n"
                    "    x: i32\n"
                    "    y: i32\n"
                    "}\n"
                    "main :: fn() -> i32 {\n"
                    "    p := Point{ x: 1 }\n"
                    "    return p.x\n"
                    "}\n");
    INFO(lowered.diags.renderAll());
    REQUIRE_FALSE(lowered.diags.hadError());
    std::string text = mir::print(lowered.module.functions[0]);
    REQUIRE(text.find("memzero.Point") != std::string::npos);
    REQUIRE(text.find("fieldaddr") != std::string::npos);
    REQUIRE(text.find("memcopy.Point") != std::string::npos); // literal temp -> p
    REQUIRE(text.find("Point.0") != std::string::npos);       // field index for x
}

TEST_CASE("struct params and returns move by copy", "[mir]") {
    Lowered lowered("module t\n"
                    "Point :: struct {\n"
                    "    x: i32\n"
                    "}\n"
                    "id :: fn(p: Point) -> Point {\n"
                    "    return p\n"
                    "}\n"
                    "main :: fn() -> i32 {\n"
                    "    a := Point{ x: 3 }\n"
                    "    b := id(a)\n"
                    "    return b.x\n"
                    "}\n");
    INFO(lowered.diags.renderAll());
    REQUIRE_FALSE(lowered.diags.hadError());
    std::string text = mir::print(lowered.module);
    REQUIRE(text.find("arg.tmp") != std::string::npos); // caller-copy before the call
    REQUIRE(text.find("call @t.id(") != std::string::npos);
}

TEST_CASE("array indexing lowers through ptradd", "[mir]") {
    std::string text = mirOf("buf: [4]i32\nbuf[2] = 9\nreturn buf[2]");
    REQUIRE(text.find("slot %0: [4]i32") != std::string::npos);
    REQUIRE(text.find("ptradd") != std::string::npos);
}

TEST_CASE("choice construction lowers to tag + payload stores", "[mir]") {
    Lowered lowered("module t\n"
                    "Shape :: choice {\n"
                    "    Circle(radius: f64)\n"
                    "    Empty\n"
                    "}\n"
                    "main :: fn() {\n"
                    "    a := Shape.Circle(2.5)\n"
                    "    b := Shape.Empty\n"
                    "    b = a\n"
                    "}\n");
    INFO(lowered.diags.renderAll());
    REQUIRE_FALSE(lowered.diags.hadError());
    std::string text = mir::print(lowered.module.functions[0]);
    REQUIRE(text.find("memzero.Shape") != std::string::npos);
    REQUIRE(text.find("fieldaddr v1, Shape.0") != std::string::npos); // tag slot
    REQUIRE(text.find("Shape.1") != std::string::npos);               // payload slot
    REQUIRE(text.find("Shape.Circle.0") != std::string::npos);        // payload field
    REQUIRE(text.find("const.u32 1") != std::string::npos);           // Empty's tag
}

TEST_CASE("match lowers to tag compare chains with binder slots", "[mir]") {
    Lowered lowered("module t\n"
                    "Shape :: choice {\n"
                    "    Circle(radius: f64)\n"
                    "    Rect(w: f64, h: f64)\n"
                    "    Empty\n"
                    "}\n"
                    "main :: fn() -> f64 {\n"
                    "    s := Shape.Rect(2.0, 3.0)\n"
                    "    result := 0.0\n"
                    "    match s {\n"
                    "        Circle(r) -> { result = r }\n"
                    "        Rect(w, h) -> { result = w * h }\n"
                    "        Empty -> { result = 0.0 }\n"
                    "    }\n"
                    "    return result\n"
                    "}\n");
    INFO(lowered.diags.renderAll());
    REQUIRE_FALSE(lowered.diags.hadError());
    std::string text = mir::print(lowered.module.functions[0]);
    REQUIRE(text.find("icmp.eq") != std::string::npos);
    REQUIRE(text.find("slot %") != std::string::npos);
    REQUIRE(text.find("; w") != std::string::npos); // binder slots carry names
    REQUIRE(text.find("; h") != std::string::npos);
    REQUIRE(text.find("Shape.Rect.1") != std::string::npos); // second payload field
}

TEST_CASE("integer match lowers to value compares", "[mir]") {
    std::string text = mirOf("x := 3\nr := 0\nmatch x {\n1 -> { r = 10 }\n3 -> { r = 30 }\n"
                             "_ -> { r = 0 }\n}\nreturn r");
    REQUIRE(text.find("icmp.eq") != std::string::npos);
    REQUIRE(text.find("const.i32 3") != std::string::npos);
}

TEST_CASE("the type section describes aggregate layouts", "[mir]") {
    // A struct or choice prints as just its name in the instruction stream, so
    // the module header declares each one's layout; that is what makes the
    // dump a complete serialization rather than a debugging aid (D-0026).
    Lowered lowered("module t\n"
                    "Point :: struct {\n"
                    "    x: i32\n"
                    "    y: i32\n"
                    "}\n"
                    "Line :: struct {\n"
                    "    from: Point\n"
                    "    to: Point\n"
                    "}\n"
                    "Shape :: choice {\n"
                    "    Circle(radius: f64)\n"
                    "    Box(w: i32, h: i32)\n"
                    "    Empty\n"
                    "}\n"
                    "main :: fn() -> i32 {\n"
                    "    l: Line\n"
                    "    s := Shape.Box(2, 3)\n"
                    "    return l.from.x\n"
                    "}\n");
    INFO(lowered.diags.renderAll());
    REQUIRE_FALSE(lowered.diags.hadError());
    std::string text = mir::print(lowered.module);

    // Nested aggregates are named, not inlined, and each gets its own line.
    REQUIRE(text.find("type @Line = struct { Point, Point }\n") != std::string::npos);
    REQUIRE(text.find("type @Point = struct { i32, i32 }\n") != std::string::npos);
    // Cases keep their names and tag order; an empty case prints empty parens.
    REQUIRE(text.find("type @Shape = choice { Circle(f64), Box(i32, i32), Empty() }\n")
            != std::string::npos);
    // Payload structs are declared too: `fieldaddr` names them positionally.
    REQUIRE(text.find("type @Shape.Box = struct { i32, i32 }\n") != std::string::npos);
    // Declarations precede the instruction stream they describe.
    REQUIRE(text.find("type @Line") < text.find("fn @t.main"));
}

TEST_CASE("the type section omits structural types", "[mir]") {
    // Pointers, arrays, slices and function types print in full wherever they
    // appear, so declaring them would be redundant. Printed through the module
    // printer, since the function printer never emits a type section at all.
    Lowered lowered("module t\n"
                    "main :: fn() -> i32 {\n"
                    "    buf: [4]i32\n"
                    "    p := &buf[0]\n"
                    "    f := main\n"
                    "    return p^\n"
                    "}\n");
    INFO(lowered.diags.renderAll());
    REQUIRE_FALSE(lowered.diags.hadError());
    std::string text = mir::print(lowered.module);
    REQUIRE(text.find("slot %0: [4]i32") != std::string::npos); // aggregates present
    REQUIRE(text.find("type @") == std::string::npos);
}

TEST_CASE("an int cast records its source type", "[mir]") {
    // Widths are only known to a backend, so it picks trunc/sext/zext and
    // follows the SOURCE type's signedness. Without the source type in the
    // text, a module read back from MIR would zero-extend a negative value
    // (D-0027).
    std::string text = mirOf("x: i32 = -5\ny := cast(i64, x)\nreturn cast(i32, y)");
    REQUIRE(text.find("cast.int.i64 v") != std::string::npos);
    REQUIRE(text.find(", i32\n") != std::string::npos); // the i32 -> i64 widening
    REQUIRE(text.find("cast.int.i32 v") != std::string::npos);
    REQUIRE(text.find(", i64\n") != std::string::npos); // and the narrowing back
}

TEST_CASE("casts that do not depend on the source type omit it", "[mir]") {
    // `boolext` and the float conversions derive entirely from the target, so
    // recording a source type would be noise.
    std::string text = mirOf("b := true\nn := cast(i32, b)\nf := cast(f64, n)\nreturn n");
    REQUIRE(text.find("cast.boolext.i32 v") != std::string::npos);
    REQUIRE(text.find("cast.sitofp.f64 v") != std::string::npos);
    // Neither carries a trailing type; only `cast.int` does.
    REQUIRE(text.find("cast.boolext.i32 v0, ") == std::string::npos);
}

TEST_CASE("an indirect call records the callee signature", "[mir]") {
    // A direct call recovers its signature from the callee symbol; an indirect
    // one has only a value, so the signature is printed (D-0027).
    Lowered lowered("module t\n"
                    "add :: fn(a: i32, b: i32) -> i32 {\n"
                    "    return a + b\n"
                    "}\n"
                    "main :: fn() -> i32 {\n"
                    "    f := add\n"
                    "    return f(2, 3)\n"
                    "}\n");
    INFO(lowered.diags.renderAll());
    REQUIRE_FALSE(lowered.diags.hadError());
    std::string text = mir::print(lowered.module);
    REQUIRE(text.find("calli v") != std::string::npos);
    REQUIRE(text.find("), fn(i32, i32) -> i32\n") != std::string::npos);
}

namespace {

const char* const Positioned = "module t\n"
                               "P :: struct {\n"
                               "    x: i32\n"
                               "}\n"
                               "main :: fn(p: P) -> i32 {\n"
                               "    return p.x\n"
                               "}\n";

/// Reads MIR text; gives the first error, or prints what was read with its positions.
std::string reread(const std::string& text) {
    SourceManager sm;
    DiagnosticEngine diags(sm);
    mir::ParsedModule parsed;
    if (!mir::parse(sm.addFile("t.mir", text), sm, parsed, diags))
        return "error: " + diags.diagnostics()[0].message;
    return mir::print(parsed.module, &sm);
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    size_t at = text.find(from);
    REQUIRE(at != std::string::npos);
    return text.replace(at, from.size(), to);
}

} // namespace

TEST_CASE("MIR text can carry positions", "[mir]") {
    Lowered lowered(Positioned);
    std::string text = mir::print(lowered.module, &lowered.sm);
    REQUIRE(text == "module t\n"
                    "file f1 \"test.anv\" 9 14 11 2 26 15 2 0\n"
                    "type @P = struct { i32 } !f1:9 x:27\n"
                    "fn @main(P) -> i32 { !f1:36\n"
                    "  slot %0: P ; p (param) !47 60-78\n"
                    "b0:\n"
                    "  v1 = slotaddr %0 !73\n"
                    "  v2 = fieldaddr v1, P.0 !75\n"
                    "  v3 = load.i32 v2 !73\n"
                    "  ret v3 !66\n"
                    "}\n");
    REQUIRE(reread(text) == text);
}

TEST_CASE("bad positions in MIR text are errors", "[mir]") {
    Lowered lowered(Positioned);
    std::string text = mir::print(lowered.module, &lowered.sm);
    auto fails = [&](const char* from, const char* to) {
        INFO(from << " -> " << to);
        REQUIRE(reread(replaced(text, from, to)).rfind("error: ", 0) == 0);
    };
    fails(" !73", " !80");         // behind the end of the file
    fails(" !73", " !");           // nothing
    fails(" !73", " !73 73");      // something more
    fails(" !f1:36", " !f1:36 P");
    fails(" x:27", " x:27 y:27");
    fails(" !f1:36", " !f2:36");   // no such file
    fails(" !f1:36", " !f0:36");
    fails(" !f1:36", "");          // instructions with positions, but in which file?
    fails(" x:27", "");            // a field without its name
    fails(" !47 60-78", " !47");   // a variable without its scope
    fails("file f1", "file f2");
    fails(" 15 2 0", " 15 0 0");   // an empty line has at least a line break
    fails(" 15 2 0", " 99999999999");
}
