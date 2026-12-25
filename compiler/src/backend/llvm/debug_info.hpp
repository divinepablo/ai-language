#pragma once

// DWARF (or, for MSVC targets, CodeView) debug info for the LLVM backend, built from the
// spans and slot names MIR carries (D-0035). Backend-private.

#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/mir/mir.hpp"

#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Module.h>

#include <functional>
#include <unordered_map>
#include <vector>

namespace anvil::backend {

class DebugInfo {
  public:
    using TypeTranslator = std::function<llvm::Type*(mir::TypeRef)>;

    DebugInfo(llvm::Module& module, const SourceManager& sources, Span root, bool optimized,
              TypeTranslator llvmType);

    void global(const mir::GlobalVar& g, llvm::GlobalVariable* variable);

    /// Starts a function. Instructions built until the first `at` belong to its prologue,
    /// which a breakpoint on the function skips.
    void beginFunction(const mir::Function& fn, llvm::Function* function,
                       llvm::IRBuilder<>& builder);
    /// Describes a slot stored at `storage`. `indirect`: storage holds the slot's address.
    void variable(const mir::Function& fn, uint32_t slot, llvm::Value* storage, bool indirect,
                  llvm::IRBuilder<>& builder);
    /// Gives the instructions built from here on a source position.
    void at(Span span, llvm::IRBuilder<>& builder);

    void finish() { di_.finalize(); }

  private:
    llvm::DIFile* file(FileID id);
    llvm::DIType* type(mir::TypeRef type);
    llvm::DIType* translate(mir::TypeRef type);
    llvm::DICompositeType* structure(const std::string& name, Span declaration,
                                     const std::vector<sema::Type::Field>& fields,
                                     llvm::StructType* layout);
    llvm::DICompositeType* choice(mir::TypeRef type);
    llvm::DIDerivedType* member(const std::string& name, Span declaration, llvm::DIType* type,
                                uint64_t size, uint64_t offset);
    llvm::DISubroutineType* signature(mir::TypeRef type);
    llvm::DIScope* scopeAt(Span span);
    uint64_t sizeInBits(llvm::Type* type) const;

    llvm::Module& module_;
    llvm::DIBuilder di_;
    const SourceManager& sources_;
    TypeTranslator llvmType_;
    llvm::DICompileUnit* unit_ = nullptr;
    llvm::DISubprogram* function_ = nullptr;
    std::unordered_map<uint32_t, llvm::DIFile*> files_;
    std::unordered_map<mir::TypeRef, llvm::DIType*> types_;
    struct Scope {
        Span span;
        llvm::DIScope* scope;
    };
    std::vector<Scope> scopes_; // of the current function, outer before inner
};

} // namespace anvil::backend
