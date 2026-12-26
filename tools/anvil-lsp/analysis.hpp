#pragma once

// Answers editor questions about one file from what the compiler says about it and
// everything it imports. Offsets are bytes; server.cpp converts positions.

#include "buffers.hpp"

#include "anvil/diagnostics/source_manager.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace anvil::lsp {

/// One use or declaration of a name in the analyzed file.
struct Occurrence {
    Span span;
    Span definition;  // invalid for built-in names
    std::string text; // the declaration as Anvil source, for hover
    std::string doc;
};

struct Diagnostic {
    Span span; // invalid when it is about no place in particular
    std::string message;
    std::string code;
    std::vector<std::string> helps;
    std::vector<std::pair<Span, std::string>> notes;
};

/// Something the file declares.
struct Declaration {
    // Values are the protocol's SymbolKind.
    enum Kind {
        Field = 8,
        Choice = 10,
        Function = 12,
        Variable = 13,
        Constant = 14,
        Case = 22,
        Struct = 23,
    };
    std::string name;
    Kind kind;
    Span span;
    Span nameSpan;
    std::vector<Declaration> members;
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

class Analysis {
  public:
    /// Analyzes `file`, with `text` in it, as the root of a program.
    Analysis(const std::filesystem::path& file, const std::string& text, const Buffers& buffers);

    /// Why there is nothing here: the compiler is missing or broken. Empty if all is well.
    const std::string& failure() const { return failure_; }

    const SourceManager& sources() const { return sources_; }
    FileID rootFile() const { return files_[0].id; }
    /// What `anvilc1 --check` reports.
    const std::vector<Diagnostic>& diagnostics() const { return diagnostics_; }
    const std::vector<Declaration>& declarations() const { return declarations_; }
    /// The `use` in the root file through which `file` was loaded; invalid if there is none.
    Span importOf(FileID file) const;

    /// In the order of the text.
    const std::vector<Occurrence>& occurrences() const { return occurrences_; }
    const Occurrence* occurrenceAt(uint32_t offset) const;
    /// Hover text (Markdown) for the token at `offset`; empty when there is none.
    std::string hover(uint32_t offset) const;

    /// Completes the name ending at `offset` of `text`.
    static std::vector<Completion> complete(const std::filesystem::path& file,
                                            const std::string& text, uint32_t offset,
                                            const Buffers& buffers);

  private:
    struct File {
        FileID id;
        std::string module;
    };
    struct Use {
        std::string module;
        Span span;
    };

    /// [begin, end] in the root file.
    Span inRoot(const tool::Json& range) const;
    /// [file, begin, end]; invalid if `place` is null.
    Span spanOf(const tool::Json& place) const;
    Span clamped(FileID file, tool::Range range) const;
    std::vector<Declaration> declarationsIn(const tool::Json& list) const;

    std::string failure_;
    SourceManager sources_;
    std::vector<File> files_; // the root first, then in the order they were loaded
    std::vector<Use> uses_;   // the root's
    std::vector<Diagnostic> diagnostics_;
    std::vector<Declaration> declarations_;
    std::vector<Occurrence> occurrences_;
    std::vector<Span> keywords_;
};

} // namespace anvil::lsp
