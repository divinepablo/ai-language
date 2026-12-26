#!/usr/bin/env python3
"""`anvilc1 query`: what the compiler tells the tools (D-0046).

The tests of `anvil`, the language server and the REPL cover the answers they use.
This one covers the formatter's rules, the parts of the answers that those tests
cannot tell apart, and that every input gets an answer: broken sources are what an
editor asks about most of the time.

Usage: query_test.py --anvilc1 <path> --root <repo> --workdir <dir>
"""

import argparse
import concurrent.futures
import json
import os
import pathlib
import random
import shutil
import subprocess
import sys

MUTANTS = 300


class Compiler:
    def __init__(self, path: str, work: pathlib.Path):
        self.path = path
        self.work = work

    def run(self, *args) -> subprocess.CompletedProcess:
        return subprocess.run([self.path, "query", *map(str, args)], capture_output=True,
                              timeout=60)

    def ask(self, kind: str, path, *options) -> dict:
        result = self.run(kind, path, *options)
        assert result.returncode == 0 and not result.stderr, \
            f"query {kind} {path}: exit code {result.returncode}\n{result.stderr.decode()}"
        # Text that is not UTF-8 comes back as it was.
        return json.loads(result.stdout.decode("utf-8", "surrogateescape"))

    def write(self, name: str, text: str) -> pathlib.Path:
        path = self.work / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="")
        return path


def check(actual, expected, what: str) -> None:
    assert actual == expected, f"{what}\n  got      {actual!r}\n  expected {expected!r}"


# ---------------------------------------------------------------------------
# format
# ---------------------------------------------------------------------------

# (statements, the same laid out)
BODIES = [
    # Operators, prefixes and pointers.
    ("x:=a+b*-c", "    x := a + b * -c"),
    ("x := a - - b", "    x := a - -b"),
    ("p :^ ^ u8 = & x", "    p: ^^u8 = &x"),
    ("p ^ . y [ 1 ] = q^+1", "    p^.y[1] = q^ + 1"),
    ("x := a~b & ~c", "    x := a ~ b & ~c"),
    ("x := cast( ^ u8 , sizeof ( [4] ^i32 ) )", "    x := cast(^u8, sizeof([4]^i32))"),
    ("return-1", "    return -1"),
    ("a: []u8\nb:[ 2 ][ 3 ]i32", "    a: []u8\n    b: [2][3]i32"),
    # Struct literals and blocks.
    ("p := Point {x:1,y:2}", "    p := Point{ x: 1, y: 2 }"),
    ("p := Point { }", "    p := Point{}"),
    ("if ready{\ngo()\n}else if (Point{x:1}).x==1{\n}else{\n}",
     "    if ready {\n        go()\n    } else if (Point{ x: 1 }).x == 1 {\n"
     "    } else {\n    }"),
    ("for i in 0 .. n{\n}", "    for i in 0..n {\n    }"),
    ("f: fn(i32)->i32 = g\np := P{x:1}", "    f: fn(i32) -> i32 = g\n    p := P{ x: 1 }"),
    # Continuations are indented, and the author's line breaks stay.
    ("x := a +\nb\ny := g(1,\n2)",
     "    x := a +\n        b\n    y := g(1,\n        2)"),
    ("\n\na()\n\n\n\nb()\n\n", "    a()\n\n    b()"),
    ("a();b();", "    a(); b()"),
    ("if x { a();b() }", "    if x { a(); b() }"),
    # Comments.
    ("a() # one\nlonger() # two\n\nb() # apart",
     "    a()       # one\n    longer()  # two\n\n    b()  # apart"),
    ("  # above\na()\n# last", "    # above\n    a()\n    # last"),
    ('x := "# not a comment"', '    x := "# not a comment"'),
]

FILES = [
    ("module t\nf::fn( a:i32 )->Point{\nreturn Point{x:a}\n}\n",
     "module t\nf :: fn(a: i32) -> Point {\n    return Point{ x: a }\n}\n"),
    ("module t\nf :: fn(a: i32,\nb: i32) {\ng()\n}\n",
     "module t\nf :: fn(a: i32,\n    b: i32) {\n    g()\n}\n"),
    ("# header\nmodule t\nA :: 1 # one\n       # more\nLONG :: 2\n",
     "# header\nmodule t\nA    :: 1  # one\n           # more\nLONG :: 2\n"),
    ("module t\r\nA::1\r\n", "module t\nA :: 1\n"),
    ("module t\npub   f::fn( ){\n}\npub x:i32\npub A::1\nLONG::2\n",
     "module t\npub f :: fn() {\n}\npub x: i32\npub A :: 1\nLONG  :: 2\n"),
]


def test_format(c: Compiler) -> None:
    cases = [(f"module t\nf :: fn() {{\n{body}\n}}\n", f"module t\nf :: fn() {{\n{out}\n}}\n")
             for body, out in BODIES] + FILES
    for source, expected in cases:
        for text in (source, expected):  # formatting again changes nothing
            check(c.ask("format", c.write("format.anv", text)).get("formatted"), expected, text)
    broken = c.ask("format", c.write("format.anv", "module t\nf :: fn( {\n}\n"))
    assert "formatted" not in broken and broken["diagnostics"], broken


# ---------------------------------------------------------------------------
# The other questions
# ---------------------------------------------------------------------------

SHAPES = """# What a file says about itself.
module shapes

use std.mem
use parts.size

# An area.
#   Indented.
pub area :: fn(w: i32, h: i32) -> i32 {
    return size.twice(w) * h
}

puts :: extern fn(s: ^u8) -> i32

Shape :: choice {
    Dot
    Box(w: i32)
}

Point :: struct {
    x: i32
}

LIMIT :: 10
count: i32
"""
SIZE = "module parts.size\n\npub twice :: fn(n: i32) -> i32 {\n    return n * 2\n}\n"


def test_outline(c: Compiler) -> None:
    path = c.write("shapes.anv", SHAPES)
    answer = c.ask("outline", path)
    text = lambda span: SHAPES[span[0]:span[1]]
    check(answer["doc"], "What a file says about itself.", "doc")
    check([(d["kind"], text(d["nameSpan"])) for d in answer["declarations"]],
          [("function", "area"), ("function", "puts"), ("choice", "Shape"),
           ("struct", "Point"), ("constant", "LIMIT"), ("variable", "count")], "declarations")
    check([d["name"] for d in answer["declarations"] if d.get("public")], ["area"], "public")
    area, puts, shape, point = answer["declarations"][:4]
    check(area["doc"], "An area.\n  Indented.", "a declaration's doc")
    check((area["parameters"], area.get("returns"), text(area["body"])[0]), (2, True, "{"),
          "a function")
    check((puts.get("extern"), "body" in puts), (True, False), "an extern function")
    check([(m["kind"], m["name"]) for m in shape["members"] + point["members"]],
          [("case", "Dot"), ("case", "Box"), ("field", "x")], "members")
    check([(u["module"], text(u["span"])) for u in answer["files"][0]["uses"]],
          [("std.mem", "use std.mem"), ("parts.size", "use parts.size")], "uses")
    check([(text(t[:2]), t[2]) for t in answer["tokens"][:3]],
          [("module", "KwModule"), ("shapes", "Identifier"), ("\n", "Terminator")], "tokens")
    # The tokens of something that is no file at all: what the REPL is given.
    answer = c.ask("outline", c.write("entry.anv", "x := f(1,"))
    check([t[2] for t in answer["tokens"]][:5],
          ["Identifier", "ColonEq", "Identifier", "LParen", "IntLit"], "tokens of an entry")


def test_overlays(c: Compiler) -> None:
    """Unsaved text counts, whatever the path to its file looks like."""
    c.write("parts/size.anv", SIZE)
    path = c.write("shapes.anv", SHAPES)
    check(c.ask("index", path)["diagnostics"], [], "nothing is wrong")

    other = c.write("unsaved", SIZE.replace("twice", "thrice"))
    dotted = c.work / "parts" / ".." / "parts" / "size.anv"
    answer = c.ask("index", path, "--overlay", dotted, other)
    check([d["code"] for d in answer["diagnostics"]], ["E0203"], "an import changed")

    root = c.write("unsaved_root", "module shapes\nmain :: fn() { gone() }\n")
    answer = c.ask("index", path, "--overlay", path, root)
    check([(d["code"], d["span"]) for d in answer["diagnostics"]], [("E0200", [0, 29, 33])],
          "the root changed")
    # A file that is not there yet.
    answer = c.ask("index", "nowhere.anv", "--overlay", "nowhere.anv", root)
    check([d["code"] for d in answer["diagnostics"]], ["E0200"], "a new file")


def test_errors(c: Compiler) -> None:
    source = "module bad\nmain :: fn() {\n    x: u8 = cast(i32, 1)\n}\n"
    path = c.write("bad.anv", source)
    printed = subprocess.run([c.path, "--check", str(path)], capture_output=True, text=True)
    one, = c.ask("index", path)["diagnostics"]
    file, begin, end = one["span"]
    check((one["code"], file, source[begin:end]), ("E0300", 0, "cast(i32, 1)"), "an error")
    assert printed.stderr.startswith(one["text"]), (printed.stderr, one["text"])
    check([d["code"] for d in c.ask("index", c.work / "none.anv")["diagnostics"]], ["E0600"],
          "a file that cannot be read")
    # Errors in types do not hide the rest from an editor; syntax errors hide them.
    answer = c.ask("index", c.write("bad.anv", "module bad\nf :: fn() { zork }\ng :: fn( {\n"))
    check({d["code"] for d in answer["diagnostics"]}, {"E0100"}, "syntax errors come first")
    assert any(e["text"] == "f :: fn()" for e in answer["entities"]), answer["entities"]


def test_names(c: Compiler) -> None:
    source = ("module names\nPoint :: struct {\n    # Across.\n    x: i32\n}\n"
              "f :: fn(p: ^Point) {\n    a := 1\n    if true {\n        a := 2.5\n"
              "        HERE\n    }\n    b := 1\n}\n")
    at = source.index("HERE")
    path = c.write("names.anv", source)
    names = c.ask("names", path, f"--at={at}")["names"]
    check([n["detail"] for n in names if n["name"] == "a"], ["a: f64", "a: i32"],
          "the innermost comes first")
    check({n["name"]: n["kind"] for n in names},
          {"a": "variable", "p": "variable", "f": "function", "Point": "type", "str": "type"},
          "names in scope")
    c.write("names.anv", source.replace("HERE", "p.HERE"))
    check(c.ask("names", path, f"--at={at + 2}")["names"],
          [{"kind": "field", "name": "x", "detail": "i32", "pointer": True, "doc": "Across."}],
          "members")


def test_statements(c: Compiler) -> None:
    source = ("module repl\nPoint :: struct { x: i32, y: [2]f64 }\nentry :: fn() {\n"
              "    p := Point{ x: 1 }\n    p.x + 1\n    p.x = 2\n}\n")
    answer = c.ask("statements", c.write("entry.anv", source))
    types = answer["types"]
    first, second, third = answer["statements"]
    begin, end = first["value"]
    check((first["kind"], first["name"], source[begin:end]), ("variable", "p", "Point{ x: 1 }"),
          "a variable")
    point = types[first["type"]]
    check((point["kind"], point["name"], point["file"]), ("struct", "Point", 0), "its type")
    x, y = (types[f["type"]] for f in point["fields"])
    check((x["name"], y["kind"], y["size"], types[y["element"]]["name"]),
          ("i32", "array", 2, "f64"), "its fields")
    check((second["kind"], types[second["type"]]["name"]), ("expression", "i32"), "a value")
    check(third["kind"], "other", "an assignment")


def test_mir(c: Compiler) -> None:
    """The REPL runs what a checked build of the same program would."""
    path = c.write("program.anv", "module program\nmain :: fn() -> i32 {\n    a: [3]i32\n"
                                  "    i := 1\n    return a[i]\n}\n")
    printed = subprocess.run([c.path, "--emit=mir", "--checks", str(path), "-o",
                              str(c.work / "program.mir")], capture_output=True, text=True)
    check(printed.returncode, 0, printed.stderr)
    check(c.ask("mir", path)["mir"], (c.work / "program.mir").read_text(encoding="utf-8"), "MIR")


def test_usage(c: Compiler) -> None:
    path = c.write("a.anv", "module a\n")
    for args in ([], ["index"], ["colour", path], ["index", path, "--at=x"], ["index", path, "-g"],
                 ["index", path, "--overlay", path]):
        result = c.run(*args)
        check((result.returncode, result.stdout), (2, b""), f"query {args}")


# ---------------------------------------------------------------------------
# Broken sources
# ---------------------------------------------------------------------------

PIECES = [b"\n", b"{", b"}", b"(", b")", b"[", b"\"", b"'", b".", b"=", b"::", b"^", b"#", b",",
          b"use ", b"struct {", b"choice {", b"match x {", b"fn(", b"\xff", b"\0", b"\r\n"]


def mutate(source: bytes, rng: random.Random) -> bytes:
    for _ in range(rng.randint(1, 4)):
        at = rng.randrange(len(source) + 1)
        end = min(len(source), at + rng.choice([1, 3, 20, 200]))
        choice = rng.randrange(4)
        if choice == 0:
            source = source[:at] + source[end:]
        elif choice == 1:
            source = source[:at] + rng.choice(PIECES) + source[at:]
        elif choice == 2:
            source = source[:at] + source[end:end + 30] + source[at:]
        else:
            source = source[:end]
    return source


def test_broken(c: Compiler, root: pathlib.Path) -> None:
    rng = random.Random(46)
    paths = sorted(p for top in ("stdlib", "self-host", "tests") for p in (root / top).rglob("*.anv"))
    cases = []
    for number in range(MUTANTS):
        path = rng.choice(paths)
        source = mutate(path.read_bytes(), rng)
        contents = c.work / "mutants" / f"{number}.anv"
        contents.parent.mkdir(exist_ok=True)
        contents.write_bytes(source)
        cases.append((path, contents, rng.randrange(len(source) + 2)))

    def one(case) -> None:
        path, contents, at = case
        for kind in ("outline", "format", "index", "names", "statements", "mir"):
            answer = c.ask(kind, path, f"--at={at}", "--overlay", path, contents)
            size = contents.stat().st_size
            for begin, end, _ in answer.get("occurrences", []):
                assert begin < end <= size, (contents, begin, end)

    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        list(pool.map(one, cases))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvilc1", required=True)
    parser.add_argument("--root", required=True)
    parser.add_argument("--workdir", required=True)
    args = parser.parse_args()
    work = pathlib.Path(args.workdir)
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    compiler = Compiler(args.anvilc1, work)
    for test in (test_format, test_outline, test_overlays, test_errors, test_names, test_statements, test_mir,
                 test_usage):
        test(compiler)
        print(f"ok: {test.__name__}")
    test_broken(compiler, pathlib.Path(args.root))
    print(f"ok: test_broken, {MUTANTS} sources")
    return 0


if __name__ == "__main__":
    sys.exit(main())
