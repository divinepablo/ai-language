#pragma once

// Answers editor questions about one file by running the compiler's own front end over
// it and everything it imports. Offsets are bytes; server.cpp converts positions.

#include "anvil/ast/ast.hpp"
#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/loader/module_loader.hpp"
#include "anvil/sema/sema.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace anvil::lsp {

/// One use or declaration of a name in the analyzed file.
struct Occurrence {
    Span span;
    Span definition;  // invalid for built-in names
    std::string text; // the declaration as Anvil source, for hover
};

struct Completion {
    // Values are the protocol's CompletionItemKind.
    enum Kind {
        Function = 3,
        Field = 5,
        Variable = 6,
        Module = 9,
        EnumMember = 20,
        Constant = 21,
        Struct = 22,
        Keyword = 14
    };
    std::string label;
    Kind kind;
    std::string detail;
    std::string doc;
    bool needsDeref = false; // 'p.x' has to become 'p^.x'
};

/// Unsaved contents of open files; everything else is read from disk.
using Overlay = std::function<std::optional<std::string>(const std::filesystem::path&)>;

class Analysis {
  public:
    /// Analyzes `path` as the root of a program. `text` replaces the file's contents.
    Analysis(const std::filesystem::path& path, std::string text, const Overlay& overlay);

    const SourceManager& sources() const { return sources_; }
    /// What `anvilc --check` reports.
    const DiagnosticEngine& diagnostics() const { return diags_; }
    FileID rootFile() const { return root_; }
    const ast::SourceFile* file() const { return files_.empty() ? nullptr : &files_[0]; }
    /// The `use` in the root file through which `file` was loaded, if there is one.
    const ast::UseDecl* importOf(FileID file) const;

    const std::vector<Occurrence>& occurrences() const { return occurrences_; }
    const Occurrence* occurrenceAt(uint32_t offset) const;
    /// Hover text (Markdown) for the token at `offset`; empty when there is none.
    std::string hover(uint32_t offset) const;

    /// Completes the name ending at `offset` of `text`.
    static std::vector<Completion> complete(const std::filesystem::path& path,
                                            const std::string& text, uint32_t offset,
                                            const Overlay& overlay);

    /// The comment lines directly above the declaration at `span`, without the '#'s.
    std::string docComment(Span span) const;

  private:
    friend class Indexer;

    std::string describe(const sema::Symbol& symbol) const;
    Span definitionOf(const sema::Symbol& symbol) const;
    std::vector<Completion> members(const std::string& marker) const;
    std::vector<Completion> namesInScope(uint32_t offset) const;
    Completion completionFor(const sema::Symbol& symbol) const;
    std::vector<Completion> modulePaths(const std::string& prefix) const;

    SourceManager sources_;
    DiagnosticEngine diags_;
    std::unique_ptr<ModuleLoader> loader_;
    std::filesystem::path dir_;
    std::vector<ast::SourceFile> files_;
    sema::SemaResult sema_;
    FileID root_{};
    std::vector<Occurrence> occurrences_;
};

} // namespace anvil::lsp
