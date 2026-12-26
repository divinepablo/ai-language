#pragma once

// Recursive-descent parser (declarations/statements) with Pratt precedence
// climbing (expressions). Produces the ast:: node set; on malformed input it
// reports located diagnostics and recovers at statement granularity by
// synchronizing on Terminator tokens, so one file can yield several errors.

#include "anvil/ast/ast.hpp"
#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/lexer/token.hpp"

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

namespace anvil {

class Parser {
public:
    Parser(const SourceManager& sm, FileID file, DiagnosticEngine& diags);

    ast::SourceFile parseFile();

private:
    // --- token cursor ---
    const Token& peek(size_t ahead = 0) const;
    const Token& current() const { return peek(0); }
    const Token& previous() const;
    Token advance();
    bool check(TokenKind kind) const { return current().kind == kind; }
    bool match(TokenKind kind);
    bool expect(TokenKind kind, const char* what);
    std::optional<Token> expectIdentifier(const char* what);
    std::string text(const Token& token) const;
    Span spanFrom(uint32_t begin) const;

    // --- diagnostics & recovery ---
    // One report per token: a second complaint about the token that already
    // failed is noise, so it is dropped (D-0032).
    void errorAtCurrent(std::string message, DiagCode code = DiagCode::UnexpectedToken,
                        std::string help = {});
    void errorAt(DiagCode code, Span span, std::string message, std::string help = {});
    DiagCode codeForUnexpected(TokenKind wanted) const;
    std::string helpForUnexpected(TokenKind wanted) const;
    void synchronize();                                   // to past the next Terminator
    void skipUntil(std::initializer_list<TokenKind> stops); // stop token not consumed
    void skipTerminators();
    bool expectStatementEnd();
    void synchronizeTopLevel(); // past the declaration, including any '{ ... }' body

    // --- brace matching (what to blame when a '}' is missing) ---
    struct BracePair {
        Span open, close;
    };
    uint32_t lineOf(Span span) const;
    uint32_t indentOf(Span span) const;
    bool startsLine(const Token& token) const;
    bool atMissingBrace() const; // Eof, or a top-level declaration inside a block
    void closeBrace(Span open, const char* what);
    bool openBlock(Span& open);
    void expectParen(Span open, const char* what);

    // Scoped toggle for "may a struct literal appear here": off inside paren-free
    // control-flow headers, back on inside any bracketed subexpression (D-0011).
    struct StructLitGuard {
        Parser& parser;
        bool saved;
        StructLitGuard(Parser& p, bool allow) : parser(p), saved(p.structLitOK_) {
            p.structLitOK_ = allow;
        }
        ~StructLitGuard() { parser.structLitOK_ = saved; }
    };

    // --- declarations ---
    std::optional<ast::UseDecl> parseUseDecl();
    std::optional<ast::Decl> parseDecl();
    std::optional<ast::Decl> parseNamedDecl(uint32_t begin, bool isPub);
    bool atPub() const;
    std::optional<ast::FnDecl> parseFnSignatureAndBody(const Token& name, bool isExtern);
    std::optional<ast::StructDecl> parseStructDecl(const Token& name);
    std::optional<ast::ChoiceDecl> parseChoiceDecl(const Token& name);
    void parseFieldList(std::vector<ast::FieldDef>& out, TokenKind closing);
    std::optional<std::vector<std::string>> parseDottedName(const char* what, Span& outSpan);

    // --- statements ---
    std::optional<ast::Stmt> parseStmt();
    std::optional<ast::Block> parseBlock();
    std::optional<ast::IfStmt> parseIfStmt();
    bool rejectForeignStatement(); // 'let x = 1', 'int x', 'elif x {'
    void skipHeaderedBlock();
    std::optional<ast::VarDecl> parseVarDeclTail(const Token& name);
    std::optional<ast::Pattern> parsePattern();

    // --- expressions (never fail hard: errors yield a placeholder node) ---
    ast::Expr parseExpr();
    ast::Expr parseBinary(int minPrec);
    bool rejectIncrement(const ast::Expr& operand); // 'x++', 'x--'
    ast::Expr parseUnary();
    ast::Expr parsePostfix(ast::Expr base);
    ast::Expr parsePrimary();
    ast::Expr errorExpr();

    // --- types ---
    std::optional<ast::TypeExpr> parseType();
    std::optional<ast::TypeExpr> parseTypeCore();

    const SourceManager& sm_;
    DiagnosticEngine& diags_;
    FileID file_;
    std::vector<Token> tokens_;
    size_t pos_ = 0;
    bool structLitOK_ = true;

    size_t lastErrorPos_ = SIZE_MAX;
    size_t justRejected_ = SIZE_MAX; // where a rejected 'x++' ended its statement
    size_t missingBraceReportedAt_ = SIZE_MAX;
    bool bracesUnbalanced_ = false;      // more '{' than '}' in the whole file
    std::vector<BracePair> misindented_; // pairs whose '}' belongs further out
};

} // namespace anvil
