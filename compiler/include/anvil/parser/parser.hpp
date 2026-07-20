#pragma once

// Recursive-descent parser (declarations/statements) with Pratt precedence
// climbing (expressions). Produces the ast:: node set; on malformed input it
// reports located diagnostics and recovers at statement granularity by
// synchronizing on Terminator tokens, so one file can yield several errors.

#include "anvil/ast/ast.hpp"
#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/lexer/token.hpp"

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
    void errorAtCurrent(std::string message);
    void synchronize();                                   // to past the next Terminator
    void skipUntil(std::initializer_list<TokenKind> stops); // stop token not consumed
    void skipTerminators();
    bool expectStatementEnd();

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
    std::optional<ast::Decl> parseNamedDecl();
    std::optional<ast::FnDecl> parseFnSignatureAndBody(const Token& name, bool isExtern);
    std::optional<ast::StructDecl> parseStructDecl(const Token& name);
    std::optional<ast::ChoiceDecl> parseChoiceDecl(const Token& name);
    void parseFieldList(std::vector<ast::FieldDef>& out, TokenKind closing);
    std::optional<std::vector<std::string>> parseDottedName(const char* what, Span& outSpan);

    // --- statements ---
    std::optional<ast::Stmt> parseStmt();
    std::optional<ast::Block> parseBlock();
    std::optional<ast::IfStmt> parseIfStmt();
    std::optional<ast::VarDecl> parseVarDeclTail(const Token& name);
    std::optional<ast::Pattern> parsePattern();

    // --- expressions (never fail hard: errors yield a placeholder node) ---
    ast::Expr parseExpr();
    ast::Expr parseBinary(int minPrec);
    ast::Expr parseUnary();
    ast::Expr parsePostfix(ast::Expr base);
    ast::Expr parsePrimary();
    ast::Expr errorExpr();

    // --- types ---
    std::optional<ast::TypeExpr> parseType();

    const SourceManager& sm_;
    DiagnosticEngine& diags_;
    FileID file_;
    std::vector<Token> tokens_;
    size_t pos_ = 0;
    bool structLitOK_ = true;
};

} // namespace anvil
