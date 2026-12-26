#!/usr/bin/env python3
"""The Anvil playground: a page to write a program in, and a compiler behind it.

The server only compiles. Programs come back as WebAssembly and run in the visitor's
browser, so nobody's program ever runs here (D-0040).

Usage: server.py [--port 8000] [--host 127.0.0.1] [--anvilc PATH]
"""

import argparse
import functools
import http.server
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import threading

HERE = pathlib.Path(__file__).resolve().parent
TOUR = HERE.parent / "docs" / "TOUR.md"
FILES = {
    "/": ("index.html", "text/html; charset=utf-8"),
    "/play.css": ("play.css", "text/css; charset=utf-8"),
    "/play.js": ("play.js", "text/javascript; charset=utf-8"),
    "/local.js": ("local.js", "text/javascript; charset=utf-8"),
    "/runtime.js": ("runtime.js", "text/javascript; charset=utf-8"),
    "/worker.js": ("worker.js", "text/javascript; charset=utf-8"),
}

MAX_SOURCE = 64 * 1024
COMPILE_SECONDS = 10
COMPILE_MEMORY = 2 << 30
COMPILES_AT_ONCE = threading.BoundedSemaphore(4)
WASM = ["--target=wasm32-unknown-unknown", "--checks",
        # A megabyte of stack below everything else, so that overflowing it is an error.
        "-Xlink", "-z", "-Xlink", "stack-size=1048576", "-Xlink", "--stack-first"]


def examples() -> list[dict]:
    """The single-file programs of the tour, so that there is one set to maintain."""
    found = []
    for section in re.split(r"^## \d+\. ", TOUR.read_text(encoding="utf-8"), flags=re.M)[1:]:
        program = re.search(r"^```anvil\n(module .*?)^```", section, re.S | re.M)
        if program:
            found.append({"title": section.splitlines()[0], "code": program[1]})
    return found


def limit_resources() -> None:
    import resource  # not on Windows

    if sys.platform != "darwin":  # macOS refuses this one
        resource.setrlimit(resource.RLIMIT_AS, (COMPILE_MEMORY, COMPILE_MEMORY))
    resource.setrlimit(resource.RLIMIT_CPU, (COMPILE_SECONDS, COMPILE_SECONDS))
    resource.setrlimit(resource.RLIMIT_FSIZE, (64 << 20, 64 << 20))


def compile_program(anvilc: str, source: bytes) -> tuple[bool, bytes]:
    """The module, or what is wrong with the program."""
    with tempfile.TemporaryDirectory(prefix="anvil-play-") as work, COMPILES_AT_ONCE:
        pathlib.Path(work, "program.anv").write_bytes(source)
        try:
            result = subprocess.run(
                [anvilc, "program.anv", "-o", "program.wasm", *WASM],
                cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                timeout=COMPILE_SECONDS,
                preexec_fn=None if sys.platform == "win32" else limit_resources)
        except subprocess.TimeoutExpired:
            return False, b"The program took too long to compile.\n"
        output = pathlib.Path(work, "program.wasm")
        if result.returncode == 0 and output.exists():
            return True, output.read_bytes()
        return False, result.stdout or b"The compiler stopped without a message.\n"


class Handler(http.server.BaseHTTPRequestHandler):
    timeout = 20  # seconds a client may keep a connection waiting

    def __init__(self, *args, anvilc: str, **kwargs):
        self.anvilc = anvilc
        super().__init__(*args, **kwargs)

    def reply(self, status: int, body: bytes, kind: str = "text/plain; charset=utf-8") -> None:
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Content-Security-Policy",
                         "default-src 'self' 'wasm-unsafe-eval'; style-src 'self' 'unsafe-inline'")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def do_GET(self) -> None:
        path = self.path.split("?")[0]
        if path == "/examples.json":
            self.reply(200, json.dumps(examples()).encode(), "application/json")
        elif path in FILES:
            name, kind = FILES[path]
            self.reply(200, (HERE / name).read_bytes(), kind)
        else:
            self.reply(404, b"Not found\n")

    do_HEAD = do_GET

    def do_POST(self) -> None:
        if self.path != "/compile":
            return self.reply(404, b"Not found\n")
        try:
            size = int(self.headers.get("Content-Length", ""))
        except ValueError:
            size = -1
        if size < 0 or size > MAX_SOURCE:
            # Closing with input unread would cut the reply off.
            self.rfile.read(min(max(size, 0), 1 << 20))
            self.close_connection = True
            return self.reply(413, b"Programs may have up to 64 KB.\n")
        ok, body = compile_program(self.anvilc, self.rfile.read(size))
        if ok:
            self.reply(200, body, "application/wasm")
        else:
            self.reply(422, body)


def find_compiler(given: str | None) -> str:
    built = HERE.parent / "build" / "compiler" / ("anvilc1.exe" if sys.platform == "win32" else "anvilc1")
    found = given or (str(built) if built.exists() else shutil.which("anvilc1"))
    if not found or not pathlib.Path(found).exists():
        sys.exit("cannot find 'anvilc1'; build it, put it on PATH, or pass --anvilc")
    return str(pathlib.Path(found).resolve())


def main() -> None:
    parser = argparse.ArgumentParser(description="Serve the Anvil playground.")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument("--anvilc")
    args = parser.parse_args()
    handler = functools.partial(Handler, anvilc=find_compiler(args.anvilc))
    server = http.server.ThreadingHTTPServer((args.host, args.port), handler)
    print(f"Anvil playground: http://{args.host}:{server.server_port}/", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
