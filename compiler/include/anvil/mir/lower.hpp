#pragma once

// Lowers a sema-checked AST into MIR. Language features whose codegen arrives
// in Phase 5 (structs, choices, arrays/slices, match) are reported as errors
// for now; everything Phase 4 promises (scalars, pointers, calls, control
// flow, FFI) lowers completely.

#include "anvil/ast/ast.hpp"
#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/mir/mir.hpp"
#include "anvil/sema/sema.hpp"

#include <string>

namespace anvil::mir {

/// The module checked programs report failures through. A program lowered with checks
/// has to include it (ModuleLoader::Options::implicitModules).
inline constexpr const char* RuntimeModule = "std.panic";

struct LowerOptions {
    /// When set, the program stops with a located message on an index out of bounds, a
    /// null pointer or a division by zero, instead of running into undefined behaviour
    /// (D-0035). The checks are ordinary MIR, so every backend supports them.
    const SourceManager* checks = nullptr;
};

Module lower(const ast::SourceFile& file, const sema::SemaResult& sema,
             DiagnosticEngine& diags);

/// Whole-program lowering: files[0] is the root module. Functions and globals
/// take their symbols' link names ("module.name"; extern and main stay bare).
Module lowerProgram(const std::vector<const ast::SourceFile*>& files,
                    const sema::SemaResult& sema, DiagnosticEngine& diags,
                    const LowerOptions& options = {});

} // namespace anvil::mir
