// anvilc — driver entry point.
//
// Phase 0 stub: prints a banner proving the pipeline scaffold links against LLVM.
// The real CLI (--emit, --target, -O, -o) arrives in Phase 4.

#include "anvil/backend/llvm/llvm_backend.hpp"

#include <cstdio>

int main(int /*argc*/, char** /*argv*/) {
    std::printf("anvilc 0.1.0-dev (LLVM %s, host %s)\n",
                anvil::backend::llvmVersion().c_str(),
                anvil::backend::hostTargetTriple().c_str());
    return 0;
}
