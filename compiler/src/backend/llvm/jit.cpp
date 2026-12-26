// Running generated code in this process, with LLVM's ORC JIT. Used by the REPL.

#include "anvil/backend/backend.hpp"

#include "emit.hpp"

#include <llvm/ExecutionEngine/Orc/ExecutionUtils.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/ExecutionEngine/Orc/ThreadSafeModule.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/TargetSelect.h>

namespace anvil::backend {

namespace {

class LLVMJitSession final : public JitSession {
  public:
    explicit LLVMJitSession(std::unique_ptr<llvm::orc::LLJIT> jit) : jit_(std::move(jit)) {
        // Failures also reach the caller of lookup, but there they lack the reason.
        jit_->getExecutionSession().setErrorReporter(
            [this](llvm::Error reason) { reason_ = describe(std::move(reason)); });
    }

    bool add(const mir::Module& module, std::string& error) override {
        auto context = std::make_unique<llvm::LLVMContext>();
        auto ir =
            buildIR(module, *context, {jit_->getDataLayout(), jit_->getTargetTriple()}, error);
        if (!ir)
            return false;
        llvm::orc::ResourceTrackerSP tracker = jit_->getMainJITDylib().createResourceTracker();
        if (!succeeded(jit_->addIRModule(
                           tracker, llvm::orc::ThreadSafeModule(std::move(ir), std::move(context))),
                       error))
            return false;
        // Compile now, while the module can still be taken out again.
        for (const mir::Function& fn : module.functions) {
            if (fn.isExtern)
                continue;
            reason_.clear();
            if (find(fn.name, error))
                break;
            if (!reason_.empty())
                error = reason_;
            llvm::consumeError(tracker->remove());
            return false;
        }
        return true;
    }

    void* find(const std::string& name, std::string& error) override {
        auto address = jit_->lookup(name);
        if (!address) {
            error = describe(address.takeError());
            return nullptr;
        }
        return address->toPtr<void*>();
    }

    bool define(const std::string& name, void* address, std::string& error) override {
        llvm::orc::SymbolMap symbols;
        symbols[jit_->mangleAndIntern(name)] = {llvm::orc::ExecutorAddr::fromPtr(address),
                                                llvm::JITSymbolFlags::Exported};
        return succeeded(
            jit_->getMainJITDylib().define(llvm::orc::absoluteSymbols(std::move(symbols))), error);
    }

  private:
    /// The reason in words, with missing symbols named as in the program: macOS puts a
    /// '_' in front of them.
    std::string describe(llvm::Error reason) const {
        const char prefix = jit_->getDataLayout().getGlobalPrefix();
        std::string text;
        auto append = [&text](const std::string& more) {
            text += (text.empty() ? "" : "\n") + more;
        };
        llvm::handleAllErrors(
            std::move(reason),
            [&](const llvm::orc::SymbolsNotFound& missing) {
                std::string names;
                for (const llvm::orc::SymbolStringPtr& symbol : missing.getSymbols()) {
                    llvm::StringRef name = *symbol;
                    if (prefix != '\0')
                        name.consume_front(llvm::StringRef(&prefix, 1));
                    names += (names.empty() ? "" : ", ") + name.str();
                }
                append("Symbols not found: [ " + names + " ]");
            },
            [&](const llvm::ErrorInfoBase& other) { append(other.message()); });
        return text;
    }

    static bool succeeded(llvm::Error result, std::string& error) {
        if (!result)
            return true;
        error = llvm::toString(std::move(result));
        return false;
    }

    std::unique_ptr<llvm::orc::LLJIT> jit_;
    std::string reason_;
};

} // namespace

std::unique_ptr<JitSession> createLLVMJitSession(std::string& error) {
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    auto jit = llvm::orc::LLJITBuilder().create();
    if (!jit) {
        error = llvm::toString(jit.takeError());
        return nullptr;
    }
    // Everything the host process links against, which includes the C library.
    auto process = llvm::orc::DynamicLibrarySearchGenerator::GetForCurrentProcess(
        (*jit)->getDataLayout().getGlobalPrefix());
    if (!process) {
        error = llvm::toString(process.takeError());
        return nullptr;
    }
    (*jit)->getMainJITDylib().addGenerator(std::move(*process));
    return std::make_unique<LLVMJitSession>(std::move(*jit));
}

} // namespace anvil::backend
