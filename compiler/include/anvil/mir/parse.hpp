#pragma once

/// Reads the MIR text form back into a module.
///
/// This is the seam that lets a front end which is not this one -- the Anvil
/// Stage 1 compiler -- reach the backend: it emits MIR text, and `anvilc
/// --from-mir` turns that into an object (D-0028). The reader lives beside the
/// front end rather than inside a backend, so the portability boundary
/// (invariant 1) is untouched: nothing here knows about LLVM.
///
/// Whatever `mir::print` writes, this reads; the round-trip is tested over
/// every source in the tree.

#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/mir/mir.hpp"
#include "anvil/sema/sema.hpp"
#include "anvil/sema/type.hpp"

#include <deque>
#include <string>
#include <string_view>

namespace anvil::mir {

/// A module read from text, owning the types and symbols it refers to.
///
/// `Module` is a graph of raw pointers into these two arenas, so a ParsedModule
/// must outlive any use of its `module` and is deliberately neither copyable
/// nor movable.
struct ParsedModule {
    ParsedModule() = default;
    ParsedModule(const ParsedModule&) = delete;
    ParsedModule& operator=(const ParsedModule&) = delete;

    sema::TypeContext types;
    std::deque<sema::Symbol> symbols; // deque: addresses stay stable as it grows
    Module module;
};

/// Parses the MIR text registered as `file` into `out`. Returns false and
/// reports through `diags` on malformed input, with spans into that file.
///
/// Text with positions in it registers the files that they are in with `sources`. Those
/// have the real names and line lengths, but blanks for contents.
bool parse(FileID file, SourceManager& sources, ParsedModule& out,
           DiagnosticEngine& diags);

} // namespace anvil::mir
