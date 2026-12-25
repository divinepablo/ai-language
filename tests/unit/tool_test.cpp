#include "catch_amalgamated.hpp"

#include "format.hpp"
#include "manifest.hpp"

#include <string>

using namespace anvil;

namespace {

/// Formats, and checks that formatting the result again changes nothing.
std::string fmt(const std::string& source) {
    auto once = [](const std::string& text) {
        SourceManager sources;
        DiagnosticEngine diags(sources);
        auto out = tool::formatSource(sources, sources.addFile("test.anv", text), diags);
        INFO(diags.renderAll());
        REQUIRE(out.has_value());
        return *out;
    };
    std::string result = once(source);
    REQUIRE(once(result) == result);
    return result;
}

/// Formats statements inside a function, returning them without the wrapper.
std::string fmtBody(const std::string& body) {
    std::string out = fmt("module t\nf :: fn() {\n" + body + "\n}\n");
    const std::string head = "module t\nf :: fn() {\n", tail = "\n}\n";
    REQUIRE(out.rfind(head, 0) == 0);
    return out.substr(head.size(), out.size() - head.size() - tail.size());
}

std::string manifestError(const std::string& text) {
    std::string error;
    REQUIRE_FALSE(tool::parseManifest(text, error).has_value());
    return error;
}

} // namespace

TEST_CASE("fmt spaces operators, prefixes and pointers", "[fmt]") {
    REQUIRE(fmtBody("x:=a+b*-c") == "    x := a + b * -c");
    REQUIRE(fmtBody("x := a - - b") == "    x := a - -b");
    REQUIRE(fmtBody("p :^ ^ u8 = & x") == "    p: ^^u8 = &x");
    REQUIRE(fmtBody("p ^ . y [ 1 ] = q^+1") == "    p^.y[1] = q^ + 1");
    REQUIRE(fmtBody("x := a~b & ~c") == "    x := a ~ b & ~c");
    REQUIRE(fmtBody("x := cast( ^ u8 , sizeof ( [4] ^i32 ) )") ==
            "    x := cast(^u8, sizeof([4]^i32))");
    REQUIRE(fmtBody("return-1") == "    return -1");
    REQUIRE(fmtBody("a: []u8\nb:[ 2 ][ 3 ]i32") == "    a: []u8\n    b: [2][3]i32");
}

TEST_CASE("fmt tells struct literals from blocks", "[fmt]") {
    REQUIRE(fmtBody("p := Point {x:1,y:2}") == "    p := Point{ x: 1, y: 2 }");
    REQUIRE(fmtBody("p := Point { }") == "    p := Point{}");
    REQUIRE(fmtBody("if ready{\ngo()\n}else if (Point{x:1}).x==1{\n}else{\n}") ==
            "    if ready {\n        go()\n    } else if (Point{ x: 1 }).x == 1 {\n"
            "    } else {\n    }");
    REQUIRE(fmtBody("for i in 0 .. n{\n}") == "    for i in 0..n {\n    }");
    REQUIRE(fmt("module t\nf::fn( a:i32 )->Point{\nreturn Point{x:a}\n}\n") ==
            "module t\nf :: fn(a: i32) -> Point {\n    return Point{ x: a }\n}\n");
    REQUIRE(fmtBody("f: fn(i32)->i32 = g\np := P{x:1}") ==
            "    f: fn(i32) -> i32 = g\n    p := P{ x: 1 }");
}

TEST_CASE("fmt indents continuations and keeps the author's line breaks", "[fmt]") {
    REQUIRE(fmtBody("x := a +\nb\ny := g(1,\n2)") ==
            "    x := a +\n        b\n    y := g(1,\n        2)");
    REQUIRE(fmt("module t\nf :: fn(a: i32,\nb: i32) {\ng()\n}\n") ==
            "module t\nf :: fn(a: i32,\n    b: i32) {\n    g()\n}\n");
    REQUIRE(fmtBody("\n\na()\n\n\n\nb()\n\n") == "    a()\n\n    b()");
    REQUIRE(fmtBody("a();b();") == "    a(); b()");
    REQUIRE(fmtBody("if x { a();b() }") == "    if x { a(); b() }");
}

TEST_CASE("fmt keeps comments and lines them up", "[fmt]") {
    REQUIRE(fmtBody("a() # one\nlonger() # two\n\nb() # apart") ==
            "    a()       # one\n    longer()  # two\n\n    b()  # apart");
    REQUIRE(fmtBody("  # above\na()\n# last") == "    # above\n    a()\n    # last");
    REQUIRE(fmt("# header\nmodule t\nA :: 1 # one\n       # more\nLONG :: 2\n") ==
            "# header\nmodule t\nA    :: 1  # one\n           # more\nLONG :: 2\n");
    REQUIRE(fmtBody("x := \"# not a comment\"") == "    x := \"# not a comment\"");
}

TEST_CASE("fmt refuses a file that does not parse", "[fmt]") {
    SourceManager sources;
    DiagnosticEngine diags(sources);
    FileID file = sources.addFile("test.anv", "module t\nf :: fn( {\n}\n");
    REQUIRE_FALSE(tool::formatSource(sources, file, diags).has_value());
    REQUIRE(diags.hadError());
}

TEST_CASE("manifest parsing", "[manifest]") {
    std::string error;
    auto manifest = tool::parseManifest("# comment\n[package]\nname = \"demo\" # why\n"
                                        "entry = 'lib/main.anv'\n\n[dependencies]\r\n"
                                        "geo = { path = \"../geo\" }\n",
                                        error);
    INFO(error);
    REQUIRE(manifest.has_value());
    REQUIRE(manifest->name == "demo");
    REQUIRE(manifest->sourceDir() == "lib");
    REQUIRE(manifest->dependencies.size() == 1);
    REQUIRE(manifest->dependencies[0].spec.at("path") == "../geo");

    REQUIRE(manifestError("[package]\nversion = \"1\"\n") == "1: [package] needs a 'name'");
    REQUIRE(manifestError("name = \"x\"\n") ==
            "1: 'name' must come after a section such as [package]");
    REQUIRE(manifestError("[package]\nname = x\n") == "2: 'name' must be a quoted string");
    REQUIRE(manifestError("[package]\nnmae = \"x\"\n") == "2: unknown key 'nmae' in [package]");
    REQUIRE(manifestError("[package]\nname = \"a b\"\n") ==
            "1: package name 'a b' may only use letters, digits, '_' and '-'");
    REQUIRE(manifestError("[package]\nname = \"x\"\n[dependencies]\ngeo = \"1.0\"\n") ==
            "4: write a dependency as 'geo = { path = \"../geo\" }'");
}
