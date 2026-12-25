#!/usr/bin/env python3
"""End-to-end test of the `anvil` command: what a new user does on day one.

Usage: anvil_tool_test.py --anvil <path> --workdir <dir>
"""

import argparse
import os
import pathlib
import shutil
import subprocess
import sys
import threading


class Session:
    def __init__(self, anvil: str, cwd: pathlib.Path):
        self.anvil = anvil
        self.cwd = cwd

    def __call__(self, *args: str, code: int = 0, has: str = "", stdin: str = "") -> str:
        """Runs a command and checks its exit code and output."""
        result = subprocess.run([self.anvil, *args], cwd=self.cwd, input=stdin,
                                capture_output=True, text=True, timeout=120)
        output = result.stdout + result.stderr
        if result.returncode != code or has not in output:
            sys.exit(f"FAIL: anvil {' '.join(args)}\n  exit code {result.returncode}, want {code}"
                     f"\n  output should contain {has!r}\n--- output ---\n{output}")
        return output


def write(path: pathlib.Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")


def test_projects(anvil: str, work: pathlib.Path) -> None:
    outside = Session(anvil, work)
    outside("new", "hello", has="Created hello")
    outside("new", "hello", code=1, has="already exists")
    outside("new", "bad name", code=2, has="may only use letters")
    outside("run", code=2, has="anvil new")
    outside("frobnicate", code=2, has="unknown command 'frobnicate'")
    outside("explain", "E0300", has="type mismatch")

    root = work / "hello"
    run = Session(anvil, root)
    run("run", has="Hello from Anvil!")
    run("test", has="1 passed, 0 failed")
    run("fmt", "--check")
    run("check")
    run("build", "--release", has="Built build/hello")
    # Commands work from any directory inside the project.
    Session(anvil, root / "src")("run", has="Hello from Anvil!")

    # Exit codes, arguments and standard input reach the program and come back.
    write(root / "src/main.anv",
          "module main\n\nuse std.io\n\nmain :: fn(argc: i32, argv: ^^u8) -> i32 {\n"
          "    io.putchar(io.getchar())\n    return argc + cast(i32, argv[1][0])\n}\n")
    run("run", "--", "0 'q\"", code=50, has="Z", stdin="Z")
    run("run", "x", code=2, has="no such file: x")

    # A broken program fails with the compiler's message; the test imports it no more.
    write(root / "src/main.anv", "module main\n\nmain :: fn() -> i32 {\n    return x\n}\n")
    run("run", code=1, has="error[E0200]")
    run("check", code=1, has="error[E0200]")

    write(root / "anvil.toml", "[package]\nname = 5\n")
    run("check", code=1, has="anvil.toml:2: 'name' must be a quoted string")


def test_dependencies(anvil: str, work: pathlib.Path) -> None:
    def package(name: str, deps: str = "") -> None:
        write(work / name / "anvil.toml",
              f'[package]\nname = "{name}"\n\n[dependencies]\n{deps}')

    package("app", 'shapes = { path = "../shapes" }\n')
    package("shapes", 'units = { path = "../units" }\n')
    package("units", 'shapes = { path = "../shapes" }\n')  # a cycle of packages is fine
    write(work / "units/src/units.anv", "module units\n\nSCALE :: 7\n")
    write(work / "shapes/src/shapes.anv",
          "module shapes\n\nuse units\n\nside :: fn() -> i32 {\n    return units.SCALE\n}\n")
    write(work / "app/src/main.anv",
          "module main\n\nuse shapes\n\nmain :: fn() -> i32 {\n    return shapes.side()\n}\n")
    app = Session(anvil, work / "app")
    app("run", code=7)
    package("app", 'shapes = { path = "../nowhere" }\n')
    app("run", code=1, has="dependency 'shapes' has no anvil.toml")


def test_testing(anvil: str, work: pathlib.Path) -> None:
    root = work / "checks"
    write(root / "anvil.toml", '[package]\nname = "checks"\n')
    write(root / "src/main.anv",
          "module main\n\nuse std.testing\n\ndouble :: fn(x: i64) -> i64 {\n    return x * 2\n}\n"
          "\nmain :: fn() -> i32 {\n    return 0\n}\n"
          "\ntest_double :: fn() {\n    testing.expect_eq(double(2), 4, \"double(2)\")\n}\n")
    write(root / "tests/deep/bad_test.anv",
          "module deep.bad_test\n\nuse std.testing\n\n"
          "test_wrong :: fn() {\n"
          "    testing.expect_eq(1, 2, \"one\")\n"
          "    testing.expect(false, \"truth\")\n}\n\n"
          "test_crash :: fn() {\n    p := cast(^i32, cast(usize, 0))\n    p^ = 1\n}\n\n"
          "test_fine :: fn() {\n    testing.expect_str(\"a\", \"a\", \"text\")\n}\n")
    run = Session(anvil, root)
    out = run("test", code=1, has="2 passed, 2 failed")
    for expected in ("ok    main.test_double", "FAIL  bad_test.test_wrong",
                     "check failed: one: got 1, want 2", "check failed: truth",
                     "FAIL  bad_test.test_crash", "the test crashed", "ok    bad_test.test_fine"):
        if expected not in out:
            sys.exit(f"FAIL: test output lacks {expected!r}\n{out}")
    run("test", "--filter", "double", has="1 passed, 0 failed")
    run("test", "--filter", "nothing", code=1, has="No tests found matching 'nothing'")
    run("test", "src/main.anv", has="1 passed, 0 failed")

    write(root / "tests/arg_test.anv", "module arg_test\n\ntest_x :: fn(a: i32) {\n}\n")
    run("test", "tests/arg_test.anv", code=1, has="a test takes no parameters")
    write(root / "tests/arg_test.anv", "module other\n\ntest_x :: fn() {\n}\n")
    run("test", "tests/arg_test.anv", code=1, has="must be named after its module")


def test_fmt(anvil: str, work: pathlib.Path) -> None:
    root = work / "layout"
    ugly = "module a\nmain::fn()->i32{\nreturn 0\n}\n"
    write(root / "a.anv", ugly)
    write(root / "broken.anv", "module broken\nf :: fn( {\n}\n")
    run = Session(anvil, root)
    run("fmt", "a.anv", "--check", code=1, has="needs formatting: a.anv")
    assert (root / "a.anv").read_text() == ugly, "--check must not write"
    run("fmt", code=1, has="error[E0100]")  # the broken file fails, the other is still done
    assert (root / "a.anv").read_text() == "module a\nmain :: fn() -> i32 {\n    return 0\n}\n"
    run("fmt", "a.anv", "--check")
    run("fmt", "--tabs", code=2, has="no settings")


def test_watch(anvil: str, work: pathlib.Path) -> None:
    write(work / "w/w.anv", "module w\n\nmain :: fn() -> i32 {\n    return 0\n}\n")
    watcher = subprocess.Popen([anvil, "watch", "check", "w.anv"], cwd=work / "w",
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    timer = threading.Timer(60, watcher.kill)
    timer.start()
    try:
        def wait_for(text: str) -> None:
            for line in watcher.stdout:
                if text in line:
                    return
            sys.exit(f"FAIL: watch ended without printing {text!r}")

        wait_for("no errors")
        wait_for("watching")
        write(work / "w/w.anv", "module w\n\nmain :: fn() -> i32 {\n    return nope\n}\n")
        wait_for("error[E0200]")
        wait_for("watching")
        write(work / "w/w.anv", "module w\n\nmain :: fn() -> i32 {\n    return 10\n}\n")
        wait_for("no errors")
    finally:
        timer.cancel()
        watcher.kill()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anvil", required=True)
    parser.add_argument("--workdir", required=True)
    args = parser.parse_args()
    os.environ.pop("ANVIL_PATH", None)
    work = pathlib.Path(args.workdir).resolve()
    shutil.rmtree(work, ignore_errors=True)
    for test in (test_projects, test_dependencies, test_testing, test_fmt, test_watch):
        directory = work / test.__name__
        directory.mkdir(parents=True)
        test(args.anvil, directory)
        print(f"ok: {test.__name__}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
