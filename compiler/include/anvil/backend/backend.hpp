#pragma once

// The portability boundary. Everything above it (diagnostics, lexer, parser,
// ast, sema, mir) is target-agnostic and LLVM-free; every backend consumes MIR
// through this interface and nothing else. The driver depends on this header
// and on createLLVMBackend(), never on an LLVM type.

#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/mir/mir.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace anvil::backend {

struct TargetOptions {
    std::string targetTriple; // empty: the host triple
    int optLevel = 0;         // 0..3
    /// When set, the output carries debug info: these are the files that the module's
    /// spans point into.
    const SourceManager* debugSources = nullptr;
};

/// What a backend should produce for one invocation.
enum class EmitKind {
    Object,  // native object file
    Assembly,// native assembly text
    IR,      // backend-specific IR text (LLVM IR); optional
};

class CodegenBackend {
public:
    virtual ~CodegenBackend() = default;

    /// Human-readable backend name for diagnostics ("LLVM 22.1.5").
    virtual std::string name() const = 0;

    /// The default target triple when TargetOptions::targetTriple is empty.
    virtual std::string hostTriple() const = 0;

    /// Target architectures this build can generate code for, as
    /// "<name> - <description>" lines. Drives `anvilc --print-targets`.
    virtual std::vector<std::string> supportedTargets() const = 0;

    /// Translates `module` and writes the requested artifact to `outputPath`.
    /// Returns false after reporting the reason through `error`.
    virtual bool emit(const mir::Module& module, const TargetOptions& options, EmitKind kind,
                      const std::filesystem::path& outputPath, std::string& error) = 0;
};

/// Runs code in this process, a module at a time. Later modules can use the functions and
/// globals of earlier ones, declared there as extern.
class JitSession {
public:
    virtual ~JitSession() = default;

    /// Compiles `module` and adds its definitions.
    virtual bool add(const mir::Module& module, std::string& error) = 0;

    /// The address of a function or global; null, with `error` set, when there is none.
    virtual void* find(const std::string& name, std::string& error) = 0;

    /// Makes `name` refer to a function or variable of the host program, ahead of the
    /// C library's.
    virtual bool define(const std::string& name, void* address, std::string& error) = 0;
};

/// Null, with `error` set, when this machine cannot run generated code.
std::unique_ptr<JitSession> createLLVMJitSession(std::string& error);

/// The only concrete backend today. Declared here so the driver never includes
/// anything from backend/llvm/.
std::unique_ptr<CodegenBackend> createLLVMBackend();

} // namespace anvil::backend
