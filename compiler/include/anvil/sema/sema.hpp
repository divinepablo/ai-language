#pragma once

// Semantic analysis: symbol tables and scoping, name resolution, full static
// type checking with NO implicit conversions (conversions are spelled
// cast(T, x)), and trivial constant folding for array sizes, constants, and
// global initializers.
//
// The "typed AST" is the parse AST plus the side tables in SemaResult, keyed by
// node address (AST nodes are stable in memory once parsing finishes). This
// keeps ast:: free of sema types and the dependency direction intact (D-0012).

#include "anvil/ast/ast.hpp"
#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/sema/type.hpp"

#include <memory>
#include <unordered_map>
#include <vector>

namespace anvil::sema {

struct Symbol {
    enum class Kind { Var, Param, Fn, Const, TypeName, Module };

    Kind kind = Kind::Var;
    std::string name;
    std::string linkName; // object-file symbol name: "<module>.<name>", bare for extern/main
    Span span;            // declaration site
    const Type* type = nullptr; // Var/Param/Fn/Const: value type; TypeName: the named type
    bool isGlobal = false;
    bool isPub = false; // top-level names: other modules may use it
    const ast::FnDecl* fnDecl = nullptr; // Kind::Fn
    uint32_t moduleIndex = 0; // Kind::Module: the module the alias names; else the declaring one

    // Kind::Const payload (also used for constant-folded global initializers).
    bool constIsFloat = false;
    uint64_t constInt = 0;
    double constFloat = 0.0;
};

struct SemaResult {
    TypeContext types;
    std::vector<std::unique_ptr<Symbol>> symbols;

    /// Type of every checked expression.
    std::unordered_map<const ast::Expr*, const Type*> exprTypes;
    /// Resolution of every IdentExpr use.
    std::unordered_map<const ast::Expr*, const Symbol*> identRefs;
    /// Declaration nodes (VarDecl/Param/FnDecl/ConstDecl) to their symbols.
    std::unordered_map<const void*, const Symbol*> declSymbols;
    /// Resolution of every syntactic type annotation.
    std::unordered_map<const ast::TypeExpr*, const Type*> typeRefs;
    /// Binder symbols declared by each case pattern, in binder order
    /// (CasePattern has no per-binder AST nodes, so the pattern is the key).
    std::unordered_map<const ast::CasePattern*, std::vector<const Symbol*>> patternBinders;
};

class Sema {
public:
    Sema(const SourceManager& sm, DiagnosticEngine& diags);

    /// Analyzes one file. Always produces a result; on errors the affected nodes
    /// carry the error type, and diags.hadError() reports failure.
    SemaResult analyze(const ast::SourceFile& file);

    /// Whole-program analysis: files[0] is the root module (whose `main`
    /// keeps its bare link name); the rest are its transitive imports. `use`
    /// binds each imported module's last path segment as an alias.
    SemaResult analyzeProgram(const std::vector<const ast::SourceFile*>& files);

private:
    const SourceManager& sm_;
    DiagnosticEngine& diags_;
};

} // namespace anvil::sema
