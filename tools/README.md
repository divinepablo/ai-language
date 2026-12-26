# Developer tools

- `fetch_llvm.py` — downloads the parts of the pinned LLVM release that a build needs.
- `build.ps1` — runs any command inside the Visual Studio x64 developer environment
  (locates VS via vswhere). All build/test invocations go through this on Windows.
