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

Module lower(const ast::SourceFile& file, const sema::SemaResult& sema,
             DiagnosticEngine& diags);

} // namespace anvil::mir
