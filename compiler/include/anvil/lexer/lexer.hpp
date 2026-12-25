#pragma once

#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/lexer/token.hpp"

#include <vector>

namespace anvil {

/// Hand-written pull lexer over one file. Stateless across files: construct one per
/// file (a prerequisite for parallel compilation later). Malformed input produces a
/// diagnostic plus best-effort recovery; the token stream itself never contains error
/// tokens.
///
/// Newline handling (LANGUAGE_REFERENCE.md §2.3): a newline, or end of file, yields a
/// Terminator token iff the previous token can end a statement; `;` always yields one.
class Lexer {
public:
    Lexer(const SourceManager& sm, FileID file, DiagnosticEngine& diags);

    /// Next token; returns Eof forever once exhausted.
    Token next();

    /// Entire remaining stream, including the final Eof token.
    std::vector<Token> lexAll();

private:
    uint32_t offset() const { return static_cast<uint32_t>(cur_ - base_); }
    bool atEnd() const { return cur_ == end_; }
    char peek(uint32_t ahead = 0) const {
        return (cur_ + ahead < end_) ? cur_[ahead] : '\0';
    }
    Span spanFrom(uint32_t begin) const { return Span{file_, begin, offset()}; }
    Token make(TokenKind kind, uint32_t begin);

    Token lexIdentifierOrKeyword();
    Token lexNumber();
    Token lexString();
    Token lexChar();
    /// Consumes one plain character or escape sequence inside a string/char literal
    /// and appends the resolved byte(s) to `out`. The caller guarantees the current
    /// character is not the closing delimiter, a newline, or EOF.
    void lexEscape(std::string& out);

    void skipLineComment();
    void handleForeignComment(); // reports and skips '// ...' and '/* ... */'
    void handleInvalidCharacter();
    static bool canEndStatement(TokenKind kind);

    const SourceManager& sm_;
    DiagnosticEngine& diags_;
    FileID file_;
    const char* base_ = nullptr;
    const char* cur_ = nullptr;
    const char* end_ = nullptr;
    // Initialized to Terminator so leading blank lines emit nothing.
    TokenKind lastKind_ = TokenKind::Terminator;
};

} // namespace anvil
