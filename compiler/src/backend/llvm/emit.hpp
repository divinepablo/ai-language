#pragma once

// MIR to LLVM IR, shared by the object-file backend and the JIT. Backend-private.

#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/mir/mir.hpp"

#include <llvm/IR/DataLayout.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/TargetParser/Triple.h>

#include <memory>
#include <string>

namespace anvil::backend {

struct IRTarget {
    llvm::DataLayout layout;
    llvm::Triple triple;
    const SourceManager* debugSources = nullptr; // null: no debug info
    bool optimized = false;
};

/// Null, with `error` set, if the module could not be translated.
std::unique_ptr<llvm::Module> buildIR(const mir::Module& module, llvm::LLVMContext& context,
                                      const IRTarget& target, std::string& error);

} // namespace anvil::backend
