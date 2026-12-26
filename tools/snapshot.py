#!/usr/bin/env python3
"""The snapshot: the compiler that builds the compiler (D-0052).

    python tools/snapshot.py update     write self-host/snapshot/ anew
    python tools/snapshot.py check      was it written this way?

self-host/snapshot/ holds the self-hosted compiler as MIR text, one file for each OS
layer in self-host/platform/. A build turns the one for its system into a program, which
then compiles self-host/. So self-host/ and stdlib/ may use what the snapshot knows, and
a feature has to be in a snapshot before they can use it.

`update` compiles self-host/ with the snapshot that is committed, compiles it again with
the result, and has that compiler write its own source as MIR text. The text does not
depend on the system, so any machine makes the files for all of them.

`check` does the same for the commit that last changed the snapshot, and for every other
change to it in the commit or merge that is checked out, and requires the same files. A
snapshot is thus always what its predecessor makes of the source it was committed with.
The first one had no predecessor; the C++ front end made it.

Both need a build of anvilc, for its code generator, and Git.

Usage: snapshot.py update|check [--anvilc <path>] [--root <repo>] [--workdir <dir>]
"""

import argparse
import io
import os
import pathlib
import shutil
import subprocess
import sys
import tarfile
import tempfile

SUFFIX = ".exe" if sys.platform == "win32" else ""
SYSTEM = {"win32": "windows", "darwin": "macos"}.get(sys.platform, "posix")
PLATFORMS = ["macos", "posix", "windows"]
SNAPSHOT = "self-host/snapshot"
SKIPPED = 77  # what tests/CMakeLists.txt takes for "skipped"


class Failure(Exception):
    pass


def run(command, **kwargs):
    done = subprocess.run([str(part) for part in command], capture_output=True, **kwargs)
    if done.returncode != 0:
        raise Failure(f"{' '.join(map(str, command))}: exit code {done.returncode}\n"
                      + (done.stderr or done.stdout).decode(errors="replace")[:3000])
    return done.stdout


class Maker:
    """Makes snapshots with one code generator."""

    def __init__(self, backend, workdir):
        self.backend = backend
        self.workdir = workdir
        self.programs = 0

    def environment(self, tree, platform):
        env = {k: v for k, v in os.environ.items() if not k.startswith("ANVIL_")}
        # Always ';', on every system.
        env["ANVIL_PATH"] = f"{tree / 'self-host' / 'platform' / platform};{tree / 'stdlib'}"
        env["ANVIL_BACKEND"] = str(self.backend)
        return env

    def program(self):
        self.programs += 1
        return self.workdir / f"compiler{self.programs}{SUFFIX}"

    def from_text(self, text):
        out = self.program()
        source = out.with_suffix(".mir")
        source.write_bytes(text)
        run([self.backend, "--from-mir", "-O0", source, "-o", out])
        return out

    def build(self, compiler, tree):
        out = self.program()
        run([compiler, "-O0", tree / "self-host" / "main.anv", "-o", out],
            env=self.environment(tree, SYSTEM))
        return out

    def write(self, compiler, tree):
        """The compiler in `tree` as MIR text, for every system."""
        return {platform: run([compiler, "--emit=mir", tree / "self-host" / "main.anv"],
                              env=self.environment(tree, platform)).replace(b"\r\n", b"\n")
                for platform in PLATFORMS}

    def make(self, previous, tree):
        """The snapshot of the compiler in `tree`, given the files of the one before."""
        first = self.from_text(previous[SYSTEM]) if previous else self.backend
        once = self.build(first, tree)
        twice = self.build(once, tree)
        texts = self.write(twice, tree)
        if self.write(once, tree) != texts:
            raise Failure("the compiler, compiled by itself, gives other MIR than before")
        if self.write(self.from_text(texts[SYSTEM]), tree) != texts:
            raise Failure("the compiler made from the new snapshot does not give that snapshot")
        return texts


class Repository:
    def __init__(self, root):
        self.root = root

    def git(self, *args):
        return run(["git", "-C", self.root, *args])

    def committed(self, commit):
        """The snapshot in a commit, or None if it has none."""
        names = self.git("ls-tree", "-r", "--name-only", commit, "--", SNAPSHOT).decode().split()
        files = [f"{SNAPSHOT}/{platform}.mir" for platform in PLATFORMS]
        if not any(file in names for file in files):
            return None
        return {platform: self.git("cat-file", "blob", f"{commit}:{file}")
                for platform, file in zip(PLATFORMS, files)}

    def present(self):
        """The snapshot in the working tree."""
        texts = {}
        for platform in PLATFORMS:
            path = self.root / SNAPSHOT / f"{platform}.mir"
            if not path.exists():
                raise Failure(f"there is no {path}")
            texts[platform] = path.read_bytes().replace(b"\r\n", b"\n")
        return texts

    def changes(self):
        """The commits whose snapshot is to be checked, newest first."""
        if self.git("rev-parse", "--is-shallow-repository").strip() == b"true":
            raise Failure("this clone has no history to check the snapshot against; "
                          "get it with `git fetch --unshallow`")
        files = f"{SNAPSHOT}/*.mir"
        last = self.git("rev-list", "-1", "HEAD", "--", files).decode().split()
        # In a merge, everything it brings in.
        brought = self.git("rev-list", "HEAD^1..HEAD", "--", files).decode().split()
        return list(dict.fromkeys(last + brought))

    def unpack(self, commit, directory):
        data = self.git("archive", "--format=tar", commit, "self-host", "stdlib")
        with tarfile.open(fileobj=io.BytesIO(data)) as archive:
            archive.extractall(directory, filter="data")
        return directory


def difference(want, got):
    for platform in PLATFORMS:
        left, right = want[platform].split(b"\n"), got[platform].split(b"\n")
        for number in range(max(len(left), len(right))):
            w, g = ((side[number:number + 1] or [b"<end>"])[0] for side in (left, right))
            if w != g:
                return f"{platform}.mir, line {number + 1}: expected {w!r:.200}, found {g!r:.200}"
    return None


def update(repository, maker):
    texts = maker.make(repository.committed("HEAD"), repository.root)
    directory = repository.root / SNAPSHOT
    directory.mkdir(exist_ok=True)
    for platform, text in texts.items():
        (directory / f"{platform}.mir").write_bytes(text)
    print(f"wrote {', '.join(f'{SNAPSHOT}/{platform}.mir' for platform in PLATFORMS)}; "
          "commit them with, or after, the source they were made from")


def check(repository, maker):
    advice = "\nMake it with `python tools/snapshot.py update`, not by hand."
    present = repository.present()
    checked = []
    if present != repository.committed("HEAD"):
        wrong = difference(maker.make(repository.committed("HEAD"), repository.root), present)
        if wrong:
            raise Failure(f"the uncommitted snapshot is not what this source gives: {wrong}{advice}")
        checked.append("the uncommitted one")
    for commit in repository.changes():
        name = commit[:12]
        tree = repository.unpack(commit, maker.workdir / name)
        previous = repository.committed(f"{commit}^1")
        committed = repository.committed(commit)
        if committed is None:  # it removed the snapshot
            continue
        wrong = difference(maker.make(previous, tree), committed)
        if wrong:
            raise Failure(f"the snapshot of {name} is not what its source gives: {wrong}{advice}")
        checked.append(name if previous else f"{name}, the first, made by the C++ front end")
    print(f"snapshot OK: made from its source by the one before it ({'; '.join(checked)})")


def main():
    parser = argparse.ArgumentParser(description="Update or check self-host/snapshot/.")
    parser.add_argument("action", choices=["update", "check"])
    parser.add_argument("--root", default=pathlib.Path(__file__).resolve().parents[1])
    parser.add_argument("--anvilc", help="default: build/compiler/anvilc")
    parser.add_argument("--workdir", help="default: a temporary directory")
    args = parser.parse_args()

    root = pathlib.Path(args.root).resolve()
    anvilc = pathlib.Path(args.anvilc or root / "build" / "compiler" / ("anvilc" + SUFFIX)).resolve()
    if not anvilc.exists():
        sys.exit(f"there is no {anvilc}; build Anvil first, or say where it is with --anvilc")
    if not shutil.which("git") or not (root / ".git").exists():
        print("no Git repository here to compare the snapshot with", file=sys.stderr)
        return 1 if args.action == "update" or os.environ.get("CI") else SKIPPED

    with tempfile.TemporaryDirectory(prefix="anvil-snapshot-") as temporary:
        workdir = pathlib.Path(args.workdir or temporary).resolve()
        if args.workdir:
            shutil.rmtree(workdir, ignore_errors=True)
            workdir.mkdir(parents=True)
        try:
            {"update": update, "check": check}[args.action](Repository(root), Maker(anvilc, workdir))
        except Failure as failure:
            print(f"FAIL: {failure}", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
