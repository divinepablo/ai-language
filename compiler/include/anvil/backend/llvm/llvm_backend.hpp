#pragma once

// Public interface of the LLVM backend. Deliberately LLVM-free: nothing above the
// portability boundary may see an LLVM type (ARCHITECTURE.md invariant 1). The full
// CodegenBackend interface arrives in Phase 4; for Phase 0 this exposes just enough
// to prove the toolchain links.

#include <string>

namespace anvil::backend {

/// The LLVM version this backend was built against, e.g. "22.1.5".
std::string llvmVersion();

/// The LLVM default target triple for the machine anvilc is running on,
/// e.g. "x86_64-pc-windows-msvc".
std::string hostTargetTriple();

} // namespace anvil::backend
