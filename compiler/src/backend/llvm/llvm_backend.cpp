#include "anvil/backend/llvm/llvm_backend.hpp"

#include <llvm/Config/llvm-config.h>
#include <llvm/TargetParser/Host.h>

namespace anvil::backend {

std::string llvmVersion() { return LLVM_VERSION_STRING; }

std::string hostTargetTriple() { return llvm::sys::getDefaultTargetTriple(); }

} // namespace anvil::backend
