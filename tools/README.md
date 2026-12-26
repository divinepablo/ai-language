# Developer tools

- `fetch_llvm.py` — downloads the parts of the pinned LLVM release that a build needs.
- `release/package.py` — packs a build into the download for its system. The Release workflow
  runs it.
- `build.ps1` — runs any command inside the Visual Studio x64 developer environment
  (locates VS via vswhere). All build/test invocations go through this on Windows.
