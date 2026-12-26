#include "anvil/parser/parser.hpp"

#include "anvil/lexer/lexer.hpp"

#include <cassert>
#include <memory>
#include <utility>

namespace anvil {

namespace {

/// Human form of a token kind for "expected X, found Y" messages: spelled kinds
/// are quoted, open classes are described.
std::string describe(TokenKind kind) {
    switch (kind) {
    case TokenKind::Identifier:
        return "identifier";
    case TokenKind::IntLit:
        return "integer literal";
    case TokenKind::FloatLit:
        return "float literal";
    case TokenKind::StringLit:
        return "string literal";
    case TokenKind::CharLit:
        return "character literal";
    case TokenKind::Eof:
        return "end of file";
    case TokenKind::Terminator:
        return "end of statement";
    default:
        return "'" + std::string(tokenKindName(kind)) + "'";
    }
}

bool isPrimitiveTypeKw(TokenKind kind) {
    switch (kind) {
    case TokenKind::KwI8:
    case TokenKind::KwI16:
    case TokenKind::KwI32:
    case TokenKind::KwI64:
    case TokenKind::KwU8:
    case TokenKind::KwU16:
    case TokenKind::KwU32:
    case TokenKind::KwU64:
    case TokenKind::KwF32:
    case TokenKind::KwF64:
    case TokenKind::KwBool:
    case TokenKind::KwUsize:
    case TokenKind::KwIsize:
        return true;
    default:
        return false;
    }
}

/// Keywords that can only begin a statement, never continue an expression.
bool tokenStartsStatement(TokenKind kind) {
    switch (kind) {
    case TokenKind::KwIf:
    case TokenKind::KwWhile:
    case TokenKind::KwFor:
    case TokenKind::KwMatch:
    case TokenKind::KwReturn:
    case TokenKind::KwBreak:
    case TokenKind::KwContinue:
        return true;
    default:
        return false;
    }
}

bool isAssignOp(TokenKind kind) {
    switch (kind) {
    case TokenKind::Assign:
    case TokenKind::PlusEq:
    case TokenKind::MinusEq:
    case TokenKind::StarEq:
    case TokenKind::SlashEq:
    case TokenKind::PercentEq:
    case TokenKind::AmpEq:
    case TokenKind::PipeEq:
    case TokenKind::TildeEq:
    case TokenKind::ShlEq:
    case TokenKind::ShrEq:
        return true;
    default:
        return false;
    }
}

struct BinOpInfo {
    int prec;
    ast::BinaryOp op;
};

std::optional<BinOpInfo> binOpInfo(TokenKind kind) {
    using B = ast::BinaryOp;
    switch (kind) {
    case TokenKind::OrOr:
        return BinOpInfo{1, B::LogOr};
    case TokenKind::AndAnd:
        return BinOpInfo{2, B::LogAnd};
    case TokenKind::EqEq:
        return BinOpInfo{3, B::Eq};
    case TokenKind::NotEq:
        return BinOpInfo{3, B::Ne};
    case TokenKind::Lt:
        return BinOpInfo{3, B::Lt};
    case TokenKind::LtEq:
        return BinOpInfo{3, B::Le};
    case TokenKind::Gt:
        return BinOpInfo{3, B::Gt};
    case TokenKind::GtEq:
        return BinOpInfo{3, B::Ge};
    case TokenKind::Pipe:
        return BinOpInfo{4, B::BitOr};
    case TokenKind::Tilde:
        return BinOpInfo{5, B::BitXor};
    case TokenKind::Amp:
        return BinOpInfo{6, B::BitAnd};
    case TokenKind::Shl:
        return BinOpInfo{7, B::Shl};
    case TokenKind::Shr:
        return BinOpInfo{7, B::Shr};
    case TokenKind::Plus:
        return BinOpInfo{8, B::Add};
    case TokenKind::Minus:
        return BinOpInfo{8, B::Sub};
    case TokenKind::Star:
        return BinOpInfo{9, B::Mul};
    case TokenKind::Slash:
        return BinOpInfo{9, B::Div};
    case TokenKind::Percent:
        return BinOpInfo{9, B::Rem};
    default:
        return std::nullopt;
    }
}

template <class T> ast::ExprPtr box(T&& expr) {
    return std::make_unique<ast::Expr>(std::forward<T>(expr));
}

} // namespace

Parser::Parser(const SourceManager& sm, FileID file, DiagnosticEngine& diags)
    : sm_(sm), diags_(diags), file_(file) {
    Lexer lexer(sm, file, diags);
    tokens_ = lexer.lexAll();
    assert(!tokens_.empty() && tokens_.back().kind == TokenKind::Eof);
    int64_t depth = 0;
    for (const Token& token : tokens_) {
        if (token.kind == TokenKind::LBrace)
            ++depth;
        else if (token.kind == TokenKind::RBrace)
            --depth;
    }
    bracesUnbalanced_ = depth > 0;
}

// ---------------------------------------------------------------------------
// Cursor
// ---------------------------------------------------------------------------

const Token& Parser::peek(size_t ahead) const {
    size_t i = pos_ + ahead;
    if (i >= tokens_.size())
        i = tokens_.size() - 1; // Eof
    return tokens_[i];
}

const Token& Parser::previous() const { return tokens_[pos_ == 0 ? 0 : pos_ - 1]; }

Token Parser::advance() {
    Token token = tokens_[pos_];
    if (token.kind != TokenKind::Eof)
        ++pos_;
    return token;
}

bool Parser::match(TokenKind kind) {
    if (!check(kind))
        return false;
    advance();
    return true;
}

bool Parser::expect(TokenKind kind, const char* what) {
    if (match(kind))
        return true;
    errorAtCurrent(std::string("expected ") + what + ", found " + describe(current().kind),
                   codeForUnexpected(kind), helpForUnexpected(kind));
    return false;
}

std::optional<Token> Parser::expectIdentifier(const char* what) {
    if (check(TokenKind::Identifier))
        return advance();
    errorAtCurrent(std::string("expected ") + what + ", found " + describe(current().kind));
    return std::nullopt;
}

std::string Parser::text(const Token& token) const { return std::string(sm_.text(token.span)); }

Span Parser::spanFrom(uint32_t begin) const { return Span{file_, begin, previous().span.end}; }

// ---------------------------------------------------------------------------
// Diagnostics & recovery
// ---------------------------------------------------------------------------

void Parser::errorAt(DiagCode code, Span span, std::string message, std::string help) {
    diags_.error(code, span, std::move(message)).help(std::move(help));
}

void Parser::errorAtCurrent(std::string message, DiagCode code, std::string help) {
    if (pos_ == lastErrorPos_)
        return; // already reported, and the file is already rejected
    lastErrorPos_ = pos_;
    errorAt(code, current().span, std::move(message), std::move(help));
}

DiagCode Parser::codeForUnexpected(TokenKind wanted) const {
    return helpForUnexpected(wanted).empty() ? DiagCode::UnexpectedToken : DiagCode::ForeignSyntax;
}

/// A suggestion for the token that stands where `wanted` should be, when that
/// combination has one likely cause.
std::string Parser::helpForUnexpected(TokenKind wanted) const {
    if (check(TokenKind::Assign) && (wanted == TokenKind::LBrace || wanted == TokenKind::RParen))
        return "'=' assigns; use '==' to compare";
    return {};
}

void Parser::synchronizeTopLevel() {
    int depth = 0;
    while (!check(TokenKind::Eof)) {
        size_t name = atPub() ? 1 : 0;
        bool declHere = peek(name).kind == TokenKind::Identifier &&
                        peek(name + 1).kind == TokenKind::ColonColon &&
                        sm_.lineCol(file_, current().span.begin).col == 1;
        if (declHere && pos_ != lastErrorPos_)
            return;
        if (check(TokenKind::LBrace)) {
            ++depth;
        } else if (check(TokenKind::RBrace)) {
            if (depth == 0)
                return; // stray; parseFile reports it
            if (--depth == 0) {
                advance();
                return;
            }
        } else if (check(TokenKind::Terminator) && depth == 0) {
            advance();
            return;
        }
        advance();
    }
}

// ---------------------------------------------------------------------------
// Brace matching
// ---------------------------------------------------------------------------

uint32_t Parser::lineOf(Span span) const {
    return sm_.lineCol(file_, span.begin).line;
}

uint32_t Parser::indentOf(Span span) const {
    std::string_view line = sm_.lineText(file_, lineOf(span));
    size_t indent = line.find_first_not_of(" \t");
    return static_cast<uint32_t>(indent == std::string_view::npos ? line.size() : indent);
}

bool Parser::startsLine(const Token& token) const {
    return sm_.lineCol(file_, token.span.begin).col == indentOf(token.span) + 1;
}

/// True where the enclosing '{' can no longer be closed: at the end of the file,
/// or at an unindented 'name :: fn' in a file that has more '{' than '}'. The
/// second case catches the problem at the next declaration instead of at the end.
bool Parser::atMissingBrace() const {
    if (check(TokenKind::Eof))
        return true;
    size_t name = atPub() ? 1 : 0;
    if (!bracesUnbalanced_ || peek(name).kind != TokenKind::Identifier ||
        peek(name + 1).kind != TokenKind::ColonColon ||
        sm_.lineCol(file_, current().span.begin).col != 1)
        return false;
    TokenKind kw = peek(name + 2).kind;
    return kw == TokenKind::KwFn || kw == TokenKind::KwExtern || kw == TokenKind::KwStruct ||
           kw == TokenKind::KwChoice;
}

/// Consumes the '}' for `open`, or reports it missing. The '}' that is there may
/// have been written for an outer '{', in which case the pair is remembered: the
/// inner '{' is the one to blame if the file runs out of braces.
void Parser::closeBrace(Span open, const char* what) {
    if (check(TokenKind::RBrace)) {
        Token close = advance();
        if (lineOf(open) != lineOf(close.span) && startsLine(close) &&
            indentOf(close.span) < indentOf(open))
            misindented_.push_back({open, close.span});
        return;
    }
    if (missingBraceReportedAt_ == pos_)
        return; // an inner block already reported it
    missingBraceReportedAt_ = pos_;
    lastErrorPos_ = pos_;

    const BracePair* suspect = nullptr;
    for (const BracePair& pair : misindented_) {
        if (pair.open.begin > open.begin) {
            suspect = &pair;
            break;
        }
    }
    auto diag = diags_.error(DiagCode::UnclosedBrace, suspect ? suspect->open : open,
                             std::string("unclosed ") + (suspect ? "block" : what) +
                                 "; expected a matching '}'");
    if (suspect)
        diag.note(suspect->close, "this '}' closes it, but is indented to close an outer block");
    else if (!check(TokenKind::Eof))
        diag.note(current().span, "the next declaration starts here, before any '}'");
}

/// Expects the '{' of a block. When it is not there, reports once and resumes at
/// the '{' further along the line, so a mistake in a header costs one error and
/// the body is still checked.
bool Parser::openBlock(Span& open) {
    if (check(TokenKind::Terminator) && peek(1).kind == TokenKind::LBrace) {
        advance();
        errorAtCurrent("'{' must sit on the same line as what it opens", DiagCode::BracePlacement,
                       "move it to the end of the line above");
    } else if (!check(TokenKind::LBrace)) {
        errorAtCurrent("expected '{', found " + describe(current().kind),
                       codeForUnexpected(TokenKind::LBrace), helpForUnexpected(TokenKind::LBrace));
        size_t start = pos_;
        uint32_t line = lineOf(current().span);
        while (!check(TokenKind::LBrace) && !check(TokenKind::Eof) &&
               lineOf(current().span) == line)
            advance();
        if (!check(TokenKind::LBrace) || lineOf(current().span) != line) {
            pos_ = start;
            return false;
        }
    }
    open = advance().span;
    return true;
}

/// Expects the ')' for the '(' at `open`, pointing back at it when it is on
/// another line.
void Parser::expectParen(Span open, const char* what) {
    if (match(TokenKind::RParen))
        return;
    if (pos_ == lastErrorPos_)
        return;
    lastErrorPos_ = pos_;
    auto diag =
        diags_.error(codeForUnexpected(TokenKind::RParen), current().span,
                     std::string("expected ") + what + ", found " + describe(current().kind));
    diag.help(helpForUnexpected(TokenKind::RParen));
    if (lineOf(open) != lineOf(current().span))
        diag.note(open, "to match this '('");
}

void Parser::synchronize() {
    while (!check(TokenKind::Eof)) {
        if (match(TokenKind::Terminator))
            return;
        if (check(TokenKind::RBrace))
            return; // let the enclosing block loop decide
        advance();
    }
}

void Parser::skipUntil(std::initializer_list<TokenKind> stops) {
    while (!check(TokenKind::Eof)) {
        for (TokenKind stop : stops) {
            if (check(stop))
                return;
        }
        advance();
    }
}

void Parser::skipTerminators() {
    while (match(TokenKind::Terminator)) {
    }
}

bool Parser::expectStatementEnd() {
    if (match(TokenKind::Terminator))
        return true;
    if (pos_ == justRejected_)
        return true; // 'x++' at the end of a line: the statement did end here
    if (check(TokenKind::RBrace) || check(TokenKind::Eof))
        return true; // implicit before '}' and at end of file
    errorAtCurrent("expected end of statement, found " + describe(current().kind));
    synchronize();
    return false;
}

// ---------------------------------------------------------------------------
// File & declarations
// ---------------------------------------------------------------------------

ast::SourceFile Parser::parseFile() {
    ast::SourceFile file;

    skipTerminators();
    if (check(TokenKind::KwModule)) {
        Token kw = advance();
        Span nameSpan;
        if (auto path = parseDottedName("module name", nameSpan)) {
            file.moduleName = std::move(*path);
            file.moduleSpan = Span::merge(kw.span, nameSpan);
            expectStatementEnd();
        } else {
            synchronize();
        }
    } else {
        errorAtCurrent("expected 'module' declaration at start of file", DiagCode::ModuleHeader,
                       "add a first line such as 'module main'");
    }

    skipTerminators();
    while (check(TokenKind::KwUse)) {
        if (auto use = parseUseDecl())
            file.uses.push_back(std::move(*use));
        skipTerminators();
    }

    while (true) {
        skipTerminators();
        if (check(TokenKind::Eof))
            break;
        if (check(TokenKind::RBrace)) {
            // synchronize() deliberately stops at '}' for block contexts; at the top
            // level it is garbage and must be consumed or the loop cannot progress.
            errorAtCurrent("unexpected '}' at top level", DiagCode::UnexpectedToken,
                           "it has no matching '{'; remove it, or check the block above for an "
                           "extra '}'");
            advance();
            continue;
        }
        if (check(TokenKind::KwUse)) {
            errorAtCurrent("use declarations must appear before other declarations",
                           DiagCode::DeclarationPlacement,
                           "move this line up, below the 'module' line");
            if (auto use = parseUseDecl())
                file.uses.push_back(std::move(*use));
            continue;
        }
        size_t before = pos_;
        if (auto decl = parseDecl())
            file.decls.push_back(std::move(*decl));
        else if (pos_ == before)
            advance(); // absolute progress guarantee after a failed declaration
    }
    return file;
}

std::optional<ast::UseDecl> Parser::parseUseDecl() {
    Token kw = advance(); // 'use'
    Span nameSpan;
    auto path = parseDottedName("module path after 'use'", nameSpan);
    if (!path) {
        synchronize();
        return std::nullopt;
    }
    expectStatementEnd();
    return ast::UseDecl{std::move(*path), Span::merge(kw.span, nameSpan)};
}

std::optional<std::vector<std::string>> Parser::parseDottedName(const char* what, Span& outSpan) {
    auto first = expectIdentifier(what);
    if (!first)
        return std::nullopt;
    std::vector<std::string> parts{text(*first)};
    outSpan = first->span;
    while (match(TokenKind::Dot)) {
        auto next = expectIdentifier("name after '.'");
        if (!next)
            return std::nullopt;
        parts.push_back(text(*next));
        outSpan = Span::merge(outSpan, next->span);
    }
    return parts;
}

/// 'pub' is an ordinary name everywhere else, so what follows decides: a name, or
/// a keyword that parseDecl() explains belongs after the name.
bool Parser::atPub() const {
    if (!check(TokenKind::Identifier) || sm_.text(current().span) != "pub")
        return false;
    TokenKind next = peek(1).kind;
    return next == TokenKind::Identifier || next == TokenKind::KwFn ||
           next == TokenKind::KwStruct || next == TokenKind::KwChoice ||
           next == TokenKind::KwExtern;
}

std::optional<ast::Decl> Parser::parseDecl() {
    uint32_t begin = current().span.begin;
    bool isPub = atPub();
    if (isPub)
        advance();
    if (check(TokenKind::Identifier)) {
        TokenKind after = peek(1).kind;
        if (after == TokenKind::ColonColon || after == TokenKind::Colon ||
            after == TokenKind::ColonEq)
            return parseNamedDecl(begin, isPub);
        errorAtCurrent("expected declaration; top-level statements are not allowed",
                       DiagCode::DeclarationPlacement,
                       "functions are declared 'name :: fn() { ... }' and variables "
                       "'name := value'; statements go inside a function");
        synchronizeTopLevel();
        return std::nullopt;
    }
    if (check(TokenKind::KwFn) || check(TokenKind::KwStruct) || check(TokenKind::KwChoice) ||
        check(TokenKind::KwExtern)) {
        std::string keyword(tokenKindName(current().kind));
        std::string help;
        if (peek(1).kind == TokenKind::Identifier)
            help = "write '" + text(peek(1)) + " :: " + keyword + " ...'";
        errorAtCurrent("declarations are name-first in Anvil: 'name :: " + keyword + " ...'",
                       DiagCode::NameFirst, std::move(help));
        synchronizeTopLevel();
        return std::nullopt;
    }
    if (check(TokenKind::KwModule)) {
        errorAtCurrent("duplicate 'module' declaration", DiagCode::ModuleHeader,
                       "a file is one module; remove this line");
        synchronize();
        return std::nullopt;
    }
    errorAtCurrent("expected declaration, found " + describe(current().kind));
    synchronizeTopLevel();
    return std::nullopt;
}

std::optional<ast::Decl> Parser::parseNamedDecl(uint32_t begin, bool isPub) {
    Token name = advance();

    if (match(TokenKind::ColonColon)) {
        if (check(TokenKind::KwFn)) {
            auto fn = parseFnSignatureAndBody(name, /*isExtern=*/false);
            if (!fn)
                return std::nullopt;
            return ast::Decl{spanFrom(begin), isPub, std::move(*fn)};
        }
        if (check(TokenKind::KwExtern)) {
            advance();
            if (!check(TokenKind::KwFn)) {
                errorAtCurrent("expected 'fn' after 'extern', found " +
                               describe(current().kind));
                synchronize();
                return std::nullopt;
            }
            auto fn = parseFnSignatureAndBody(name, /*isExtern=*/true);
            if (!fn)
                return std::nullopt;
            return ast::Decl{spanFrom(begin), isPub, std::move(*fn)};
        }
        if (check(TokenKind::KwStruct)) {
            advance();
            auto s = parseStructDecl(name);
            if (!s)
                return std::nullopt;
            return ast::Decl{spanFrom(begin), isPub, std::move(*s)};
        }
        if (check(TokenKind::KwChoice)) {
            advance();
            auto c = parseChoiceDecl(name);
            if (!c)
                return std::nullopt;
            return ast::Decl{spanFrom(begin), isPub, std::move(*c)};
        }
        ast::Expr value = parseExpr();
        ast::ConstDecl constDecl{text(name), name.span, std::move(value)};
        ast::Decl decl{spanFrom(begin), isPub, std::move(constDecl)};
        expectStatementEnd();
        return decl;
    }

    // ':' or ':=' — a module-level variable.
    auto var = parseVarDeclTail(name);
    if (!var)
        return std::nullopt;
    ast::Decl decl{spanFrom(begin), isPub, ast::GlobalDecl{std::move(*var)}};
    expectStatementEnd();
    return decl;
}

std::optional<ast::FnDecl> Parser::parseFnSignatureAndBody(const Token& name, bool isExtern) {
    advance(); // 'fn'
    if (!expect(TokenKind::LParen, "'(' after 'fn'")) {
        synchronizeTopLevel();
        return std::nullopt;
    }

    ast::FnDecl fn;
    fn.name = text(name);
    fn.nameSpan = name.span;
    fn.isExtern = isExtern;

    if (!check(TokenKind::RParen)) {
        while (true) {
            auto pname = expectIdentifier("parameter name");
            if (!pname) {
                skipUntil({TokenKind::RParen, TokenKind::Terminator, TokenKind::LBrace,
                           TokenKind::Eof});
                break;
            }
            if (!expect(TokenKind::Colon, "':' after parameter name")) {
                skipUntil({TokenKind::RParen, TokenKind::Terminator, TokenKind::LBrace,
                           TokenKind::Eof});
                break;
            }
            auto ptype = parseType();
            if (!ptype) {
                skipUntil({TokenKind::RParen, TokenKind::Terminator, TokenKind::LBrace,
                           TokenKind::Eof});
                break;
            }
            fn.params.push_back(ast::Param{text(*pname), pname->span, std::move(*ptype)});
            if (match(TokenKind::Comma)) {
                if (check(TokenKind::RParen))
                    break; // trailing comma
                continue;
            }
            break;
        }
    }
    if (!expect(TokenKind::RParen, "')' after parameters")) {
        synchronizeTopLevel();
        return std::nullopt;
    }

    if (match(TokenKind::Arrow)) {
        auto ret = parseType();
        if (!ret) {
            synchronizeTopLevel();
            return std::nullopt;
        }
        fn.returnType = std::move(*ret);
    }

    if (isExtern) {
        expectStatementEnd();
        return fn;
    }

    auto body = parseBlock();
    if (!body) {
        synchronizeTopLevel();
        return std::nullopt;
    }
    fn.body = std::move(*body);
    return fn;
}

std::optional<ast::StructDecl> Parser::parseStructDecl(const Token& name) {
    if (!expect(TokenKind::LBrace, "'{' after 'struct'")) {
        synchronizeTopLevel();
        return std::nullopt;
    }
    ast::StructDecl decl;
    decl.name = text(name);
    decl.nameSpan = name.span;
    Span open = previous().span;
    parseFieldList(decl.fields, TokenKind::RBrace);
    closeBrace(open, "struct");
    return decl;
}

std::optional<ast::ChoiceDecl> Parser::parseChoiceDecl(const Token& name) {
    if (!expect(TokenKind::LBrace, "'{' after 'choice'")) {
        synchronizeTopLevel();
        return std::nullopt;
    }
    Span open = previous().span;
    ast::ChoiceDecl decl;
    decl.name = text(name);
    decl.nameSpan = name.span;

    while (true) {
        skipTerminators();
        if (check(TokenKind::RBrace) || atMissingBrace())
            break;
        auto cname = expectIdentifier("case name");
        if (!cname) {
            skipUntil({TokenKind::Comma, TokenKind::Terminator, TokenKind::RBrace,
                       TokenKind::Eof});
            match(TokenKind::Comma);
            continue;
        }
        ast::ChoiceCase choiceCase;
        choiceCase.name = text(*cname);
        choiceCase.nameSpan = cname->span;
        if (match(TokenKind::LParen)) {
            parseFieldList(choiceCase.fields, TokenKind::RParen);
            expect(TokenKind::RParen, "')' after case payload");
        }
        decl.cases.push_back(std::move(choiceCase));
        if (match(TokenKind::Comma))
            continue;
        if (check(TokenKind::Terminator) || check(TokenKind::RBrace))
            continue;
        errorAtCurrent("expected ',' or end of line after case, found " +
                       describe(current().kind));
        skipUntil({TokenKind::Comma, TokenKind::Terminator, TokenKind::RBrace, TokenKind::Eof});
        match(TokenKind::Comma);
    }
    closeBrace(open, "choice");
    return decl;
}

void Parser::parseFieldList(std::vector<ast::FieldDef>& out, TokenKind closing) {
    while (true) {
        skipTerminators();
        if (check(closing) || atMissingBrace())
            return;
        auto fname = expectIdentifier("field name");
        if (!fname) {
            skipUntil({TokenKind::Comma, TokenKind::Terminator, closing, TokenKind::Eof});
            match(TokenKind::Comma);
            continue;
        }
        if (!expect(TokenKind::Colon, "':' after field name")) {
            skipUntil({TokenKind::Comma, TokenKind::Terminator, closing, TokenKind::Eof});
            match(TokenKind::Comma);
            continue;
        }
        auto type = parseType();
        if (!type) {
            skipUntil({TokenKind::Comma, TokenKind::Terminator, closing, TokenKind::Eof});
            match(TokenKind::Comma);
            continue;
        }
        out.push_back(ast::FieldDef{text(*fname), fname->span, std::move(*type)});
        if (match(TokenKind::Comma))
            continue;
        if (check(TokenKind::Terminator) || check(closing))
            continue;
        errorAtCurrent("expected ',' or end of line after field, found " +
                       describe(current().kind));
        skipUntil({TokenKind::Comma, TokenKind::Terminator, closing, TokenKind::Eof});
        match(TokenKind::Comma);
    }
}

// ---------------------------------------------------------------------------
// Statements
// ---------------------------------------------------------------------------

std::optional<ast::Block> Parser::parseBlock() {
    uint32_t begin = current().span.begin;
    Span open;
    if (!openBlock(open))
        return std::nullopt;
    ast::Block block;
    while (true) {
        skipTerminators();
        if (check(TokenKind::RBrace) || atMissingBrace())
            break;
        if (auto stmt = parseStmt())
            block.stmts.push_back(std::move(*stmt));
    }
    closeBrace(open, "block");
    block.span = spanFrom(begin);
    return block;
}

std::optional<ast::Stmt> Parser::parseStmt() {
    uint32_t begin = current().span.begin;

    if (check(TokenKind::KwElse)) {
        errorAtCurrent("'else' must sit on the same line as the preceding '}'",
                       DiagCode::BracePlacement, "write '} else {' on one line");
        // Check the branch as if it were in place; its own mistakes still count.
        advance();
        if (check(TokenKind::KwIf))
            parseIfStmt();
        else
            parseBlock();
        return std::nullopt;
    }
    if (rejectForeignStatement())
        return std::nullopt;
    if (check(TokenKind::KwReturn)) {
        advance();
        std::optional<ast::Expr> value;
        if (!check(TokenKind::Terminator) && !check(TokenKind::RBrace) &&
            !check(TokenKind::Eof))
            value = parseExpr();
        ast::Stmt stmt{spanFrom(begin), ast::ReturnStmt{std::move(value)}};
        expectStatementEnd();
        return stmt;
    }
    if (check(TokenKind::KwBreak)) {
        advance();
        ast::Stmt stmt{spanFrom(begin), ast::BreakStmt{}};
        expectStatementEnd();
        return stmt;
    }
    if (check(TokenKind::KwContinue)) {
        advance();
        ast::Stmt stmt{spanFrom(begin), ast::ContinueStmt{}};
        expectStatementEnd();
        return stmt;
    }
    if (check(TokenKind::KwIf)) {
        auto ifStmt = parseIfStmt();
        if (!ifStmt)
            return std::nullopt;
        return ast::Stmt{spanFrom(begin), std::move(*ifStmt)};
    }
    if (check(TokenKind::KwWhile)) {
        advance();
        ast::Expr cond = [&] {
            StructLitGuard guard(*this, false);
            return parseExpr();
        }();
        auto body = parseBlock();
        if (!body) {
            synchronize();
            return std::nullopt;
        }
        return ast::Stmt{spanFrom(begin), ast::WhileStmt{std::move(cond), std::move(*body)}};
    }
    if (check(TokenKind::KwFor)) {
        advance();
        if (check(TokenKind::LParen))
            errorAtCurrent("'for' takes a range, without parentheses", DiagCode::ForeignSyntax,
                           "write 'for i in 0..n { ... }', or use 'while' for other loops");
        auto var = expectIdentifier("loop variable");
        if (!var) {
            skipHeaderedBlock();
            return std::nullopt;
        }
        if (!expect(TokenKind::KwIn, "'in'")) {
            synchronize();
            return std::nullopt;
        }
        ast::Expr rangeBegin, rangeEnd;
        {
            StructLitGuard guard(*this, false);
            rangeBegin = parseExpr();
            if (!expect(TokenKind::DotDot, "'..' in for range")) {
                synchronize();
                return std::nullopt;
            }
            rangeEnd = parseExpr();
        }
        auto body = parseBlock();
        if (!body) {
            synchronize();
            return std::nullopt;
        }
        return ast::Stmt{spanFrom(begin),
                         ast::ForStmt{text(*var), var->span, std::move(rangeBegin),
                                      std::move(rangeEnd), std::move(*body)}};
    }
    if (check(TokenKind::KwMatch)) {
        advance();
        ast::Expr scrutinee = [&] {
            StructLitGuard guard(*this, false);
            return parseExpr();
        }();
        Span open;
        if (!openBlock(open)) {
            synchronize();
            return std::nullopt;
        }
        ast::MatchStmt matchStmt{std::move(scrutinee), {}};
        while (true) {
            skipTerminators();
            if (check(TokenKind::RBrace) || atMissingBrace())
                break;
            auto pattern = parsePattern();
            if (!pattern) {
                skipUntil({TokenKind::Terminator, TokenKind::RBrace, TokenKind::Eof});
                continue;
            }
            if (!expect(TokenKind::Arrow, "'->' after pattern")) {
                skipUntil({TokenKind::Terminator, TokenKind::RBrace, TokenKind::Eof});
                continue;
            }
            auto body = parseBlock();
            if (!body) {
                skipUntil({TokenKind::Terminator, TokenKind::RBrace, TokenKind::Eof});
                continue;
            }
            matchStmt.arms.push_back(ast::MatchArm{std::move(*pattern), std::move(*body)});
        }
        closeBrace(open, "match");
        return ast::Stmt{spanFrom(begin), std::move(matchStmt)};
    }

    if (check(TokenKind::Identifier)) {
        TokenKind after = peek(1).kind;
        if (after == TokenKind::Colon || after == TokenKind::ColonEq) {
            Token name = advance();
            auto var = parseVarDeclTail(name);
            if (!var)
                return std::nullopt;
            ast::Stmt stmt{spanFrom(begin), ast::VarDeclStmt{std::move(*var)}};
            expectStatementEnd();
            return stmt;
        }
        if (after == TokenKind::ColonColon) {
            TokenKind kw = peek(2).kind;
            if (kw == TokenKind::KwFn || kw == TokenKind::KwExtern || kw == TokenKind::KwStruct ||
                kw == TokenKind::KwChoice) {
                errorAtCurrent("functions and types can only be declared at the top level",
                               DiagCode::DeclarationPlacement,
                               "move '" + text(current()) + "' out of this function");
                parseNamedDecl(current().span.begin, false); // its own mistakes still count
                return std::nullopt;
            }
            errorAtCurrent(
                "constant declarations ('name :: value') are only allowed at the top level",
                DiagCode::DeclarationPlacement,
                "use '" + text(current()) + " := ...' here, or move it out of the function");
            synchronize();
            return std::nullopt;
        }
    }

    // Expression statement or assignment.
    ast::Expr expr = parseExpr();
    if (isAssignOp(current().kind)) {
        Token op = advance();
        ast::Expr value = parseExpr();
        ast::Stmt stmt{spanFrom(begin),
                       ast::AssignStmt{std::move(expr), op.kind, op.span, std::move(value)}};
        expectStatementEnd();
        return stmt;
    }
    ast::Stmt stmt{spanFrom(begin), ast::ExprStmt{std::move(expr)}};
    expectStatementEnd();
    return stmt;
}

/// Statements that start the way another language would: 'let x = 1', 'int x = 1',
/// 'elif x {'. Two names in a row never start an Anvil statement, and neither does
/// a primitive type, so nothing valid is caught here.
bool Parser::rejectForeignStatement() {
    if (peek(1).kind != TokenKind::Identifier || lineOf(peek(1).span) != lineOf(current().span))
        return false;
    bool typeFirst = isPrimitiveTypeKw(current().kind);
    if (!typeFirst && !check(TokenKind::Identifier))
        return false;

    std::string first = text(current());
    std::string name = text(peek(1));
    if (first == "elif" || first == "elsif" || first == "elseif" || first == "switch") {
        errorAtCurrent("'" + first + "' is not an Anvil keyword", DiagCode::ForeignSyntax,
                       first == "switch" ? "use 'match value { pattern -> { ... } }'"
                                         : "write 'else if'");
        skipHeaderedBlock();
        return true;
    }
    if (first == "and" || first == "or" || first == "not")
        return false; // parseBinary explains these
    if (first == "let" || first == "var" || first == "const" || first == "auto" || first == "mut") {
        errorAtCurrent("variables are declared without '" + first + "'", DiagCode::NameFirst,
                       "write '" + name + " := ...'");
    } else {
        errorAtCurrent("the name comes before the type in a declaration", DiagCode::NameFirst,
                       "write '" + name + ": " + first + "'");
    }
    synchronize();
    return true;
}

/// Gives up on a statement that has a body: skips to the '{' on this line, then
/// parses the block only for its own errors.
void Parser::skipHeaderedBlock() {
    uint32_t line = lineOf(current().span);
    while (!check(TokenKind::Eof) && !check(TokenKind::LBrace) && lineOf(current().span) == line)
        advance();
    if (check(TokenKind::LBrace) && lineOf(current().span) == line)
        parseBlock();
}

std::optional<ast::IfStmt> Parser::parseIfStmt() {
    advance(); // 'if'
    ast::Expr cond = [&] {
        StructLitGuard guard(*this, false);
        return parseExpr();
    }();
    auto thenBlock = parseBlock();
    if (!thenBlock) {
        synchronize();
        return std::nullopt;
    }
    ast::IfStmt ifStmt{std::move(cond), std::move(*thenBlock), std::nullopt};
    if (match(TokenKind::KwElse)) {
        if (check(TokenKind::KwIf)) {
            auto nested = parseIfStmt();
            if (nested)
                ifStmt.elseBranch = std::make_unique<ast::IfStmt>(std::move(*nested));
        } else {
            auto elseBlock = parseBlock();
            if (elseBlock)
                ifStmt.elseBranch = std::move(*elseBlock);
            else
                synchronize();
        }
    }
    return ifStmt;
}

std::optional<ast::VarDecl> Parser::parseVarDeclTail(const Token& name) {
    if (match(TokenKind::ColonEq)) {
        ast::Expr init = parseExpr();
        return ast::VarDecl{text(name), name.span, std::nullopt, std::move(init)};
    }
    advance(); // ':'
    auto type = parseType();
    if (!type) {
        synchronize();
        return std::nullopt;
    }
    std::optional<ast::Expr> init;
    if (match(TokenKind::Assign))
        init = parseExpr();
    return ast::VarDecl{text(name), name.span, std::move(*type), std::move(init)};
}

std::optional<ast::Pattern> Parser::parsePattern() {
    uint32_t begin = current().span.begin;
    if (check(TokenKind::IntLit) || check(TokenKind::CharLit)) {
        Token token = advance();
        return ast::Pattern{token.span, ast::IntPattern{token.intValue}};
    }
    if (check(TokenKind::Identifier)) {
        Token token = advance();
        std::string name = text(token);
        if (name == "_")
            return ast::Pattern{token.span, ast::WildcardPattern{}};
        std::vector<std::string> binders;
        if (match(TokenKind::LParen)) {
            if (!check(TokenKind::RParen)) {
                while (true) {
                    auto binder = expectIdentifier("binder name");
                    if (!binder) {
                        skipUntil({TokenKind::RParen, TokenKind::Terminator, TokenKind::Eof});
                        break;
                    }
                    binders.push_back(text(*binder));
                    if (match(TokenKind::Comma))
                        continue;
                    break;
                }
            }
            expect(TokenKind::RParen, "')' after binders");
        }
        return ast::Pattern{spanFrom(begin),
                            ast::CasePattern{std::move(name), token.span, std::move(binders)}};
    }
    errorAtCurrent("expected pattern, found " + describe(current().kind), DiagCode::UnexpectedToken,
                   "a pattern is a number, a case such as 'Circle(r)', or '_'");
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------

ast::Expr Parser::parseExpr() { return parseBinary(1); }

ast::Expr Parser::parseBinary(int minPrec) {
    ast::Expr lhs = parseUnary();
    while (true) {
        auto info = binOpInfo(current().kind);
        if (!info && check(TokenKind::Identifier) &&
            lineOf(previous().span) == lineOf(current().span)) {
            // A name never follows an expression, so these can only be meant as operators.
            std::string word = text(current());
            if (word == "and" || word == "or") {
                info = word == "and" ? BinOpInfo{2, ast::BinaryOp::LogAnd}
                                     : BinOpInfo{1, ast::BinaryOp::LogOr};
                if (info->prec >= minPrec)
                    errorAtCurrent("'" + word + "' is not an Anvil operator",
                                   DiagCode::ForeignSyntax,
                                   word == "and" ? "use '&&'" : "use '||'");
            }
        }
        if (!info || info->prec < minPrec)
            return lhs;
        if (rejectIncrement(lhs))
            return lhs;
        Token op = advance();
        ast::Expr rhs = parseBinary(info->prec + 1);
        Span span = Span::merge(lhs.span, rhs.span);
        ast::BinaryExpr node{info->op, op.span, box(std::move(lhs)), box(std::move(rhs))};
        lhs = ast::Expr{span, std::move(node)};
    }
}

/// 'x++' and 'x--'. '++' is never valid; '--' can be ('a --b' subtracts a negated
/// b), so it is only reported where no operand follows.
bool Parser::rejectIncrement(const ast::Expr& operand) {
    TokenKind kind = current().kind;
    if ((kind != TokenKind::Plus && kind != TokenKind::Minus) || peek(1).kind != kind ||
        current().span.end != peek(1).span.begin)
        return false;
    if (kind == TokenKind::Minus) {
        const Token& after = peek(2);
        bool nothingLeft = after.kind == TokenKind::RBrace || after.kind == TokenKind::RParen ||
                           after.kind == TokenKind::Terminator || after.kind == TokenKind::Eof;
        bool nextStatement = lineOf(after.span) != lineOf(current().span) &&
                             after.kind != TokenKind::Identifier &&
                             tokenStartsStatement(after.kind);
        bool nextDeclaration = after.kind == TokenKind::Identifier &&
                               (peek(3).kind == TokenKind::ColonEq ||
                                peek(3).kind == TokenKind::Colon || isAssignOp(peek(3).kind));
        if (!nothingLeft && !nextStatement && !nextDeclaration)
            return false;
    }
    std::string op = kind == TokenKind::Plus ? "+" : "-";
    errorAt(DiagCode::ForeignSyntax, Span::merge(current().span, peek(1).span),
            "Anvil has no '" + op + op + "' operator",
            "write '" + std::string(sm_.text(operand.span)) + " " + op + "= 1'");
    advance();
    advance();
    lastErrorPos_ = pos_; // the newline was swallowed; do not complain about that too
    justRejected_ = pos_;
    return true;
}

ast::Expr Parser::parseUnary() {
    ast::UnaryOp op;
    switch (current().kind) {
    case TokenKind::Minus:
        op = ast::UnaryOp::Neg;
        break;
    case TokenKind::Bang:
        op = ast::UnaryOp::Not;
        break;
    case TokenKind::Tilde:
        op = ast::UnaryOp::BitNot;
        break;
    case TokenKind::Amp:
        op = ast::UnaryOp::AddrOf;
        break;
    default:
        return parsePostfix(parsePrimary());
    }
    Token opToken = advance();
    ast::Expr operand = parseUnary();
    Span span = Span::merge(opToken.span, operand.span);
    return ast::Expr{span, ast::UnaryExpr{op, box(std::move(operand))}};
}

ast::Expr Parser::parsePostfix(ast::Expr base) {
    while (true) {
        switch (current().kind) {
        case TokenKind::LParen: {
            Span open = advance().span;
            std::vector<ast::Expr> args;
            {
                StructLitGuard guard(*this, true);
                if (!check(TokenKind::RParen)) {
                    while (true) {
                        args.push_back(parseExpr());
                        if (match(TokenKind::Comma)) {
                            if (check(TokenKind::RParen))
                                break; // trailing comma
                            continue;
                        }
                        break;
                    }
                }
            }
            expectParen(open, "')' after arguments");
            Span span = spanFrom(base.span.begin);
            base = ast::Expr{span, ast::CallExpr{box(std::move(base)), std::move(args)}};
            continue;
        }
        case TokenKind::LBracket: {
            advance();
            ast::Expr index = [&] {
                StructLitGuard guard(*this, true);
                return parseExpr();
            }();
            expect(TokenKind::RBracket, "']' after index");
            Span span = spanFrom(base.span.begin);
            base = ast::Expr{span,
                             ast::IndexExpr{box(std::move(base)), box(std::move(index))}};
            continue;
        }
        case TokenKind::Dot: {
            advance();
            auto field = expectIdentifier("field name after '.'");
            if (!field)
                return base;
            Span span = spanFrom(base.span.begin);
            base = ast::Expr{span,
                             ast::FieldExpr{box(std::move(base)), text(*field), field->span}};
            continue;
        }
        case TokenKind::Arrow: { // never follows an expression
            if (peek(1).kind != TokenKind::Identifier)
                return base;
            std::string pointer(sm_.text(base.span));
            errorAtCurrent("Anvil has no '->' member access", DiagCode::ForeignSyntax,
                           "dereference, then use '.': '" + pointer + "^." + text(peek(1)) + "'");
            advance();
            Token field = advance();
            Span span = spanFrom(base.span.begin);
            base = ast::Expr{span, ast::FieldExpr{box(std::move(base)), text(field), field.span}};
            continue;
        }
        case TokenKind::Caret: {
            advance();
            Span span = spanFrom(base.span.begin);
            base = ast::Expr{span, ast::DerefExpr{box(std::move(base))}};
            continue;
        }
        case TokenKind::LBrace: {
            if (!structLitOK_)
                return base;
            auto* ident = std::get_if<ast::IdentExpr>(&base.node);
            if (!ident)
                return base;
            std::string typeName = ident->name;
            Span typeSpan = base.span;
            Span open = advance().span; // '{'
            std::vector<ast::StructLitField> fields;
            while (true) {
                skipTerminators();
                if (check(TokenKind::RBrace) || atMissingBrace())
                    break;
                auto fname = expectIdentifier("field name");
                if (!fname) {
                    skipUntil({TokenKind::Comma, TokenKind::Terminator, TokenKind::RBrace,
                               TokenKind::Eof});
                    match(TokenKind::Comma);
                    continue;
                }
                if (!expect(TokenKind::Colon, "':' after field name")) {
                    skipUntil({TokenKind::Comma, TokenKind::Terminator, TokenKind::RBrace,
                               TokenKind::Eof});
                    match(TokenKind::Comma);
                    continue;
                }
                ast::Expr value = [&] {
                    StructLitGuard guard(*this, true);
                    return parseExpr();
                }();
                fields.push_back(
                    ast::StructLitField{text(*fname), fname->span, box(std::move(value))});
                if (match(TokenKind::Comma))
                    continue;
                if (check(TokenKind::Terminator) || check(TokenKind::RBrace))
                    continue;
                errorAtCurrent("expected ',' or end of line after field value, found " +
                               describe(current().kind));
                skipUntil({TokenKind::Comma, TokenKind::Terminator, TokenKind::RBrace,
                           TokenKind::Eof});
                match(TokenKind::Comma);
            }
            closeBrace(open, "struct literal");
            Span span = spanFrom(base.span.begin);
            base = ast::Expr{span, ast::StructLitExpr{std::move(typeName), typeSpan,
                                                      std::move(fields)}};
            continue;
        }
        default:
            return base;
        }
    }
}

ast::Expr Parser::parsePrimary() {
    switch (current().kind) {
    case TokenKind::IntLit: {
        Token token = advance();
        return ast::Expr{token.span, ast::IntLitExpr{token.intValue}};
    }
    case TokenKind::FloatLit: {
        Token token = advance();
        return ast::Expr{token.span, ast::FloatLitExpr{token.floatValue}};
    }
    case TokenKind::StringLit: {
        Token token = advance();
        return ast::Expr{token.span, ast::StringLitExpr{std::move(token.stringValue)}};
    }
    case TokenKind::CharLit: {
        Token token = advance();
        return ast::Expr{token.span,
                         ast::CharLitExpr{static_cast<uint8_t>(token.intValue)}};
    }
    case TokenKind::KwTrue:
    case TokenKind::KwFalse: {
        Token token = advance();
        return ast::Expr{token.span, ast::BoolLitExpr{token.kind == TokenKind::KwTrue}};
    }
    case TokenKind::Identifier: {
        Token token = advance();
        return ast::Expr{token.span, ast::IdentExpr{text(token)}};
    }
    case TokenKind::LParen: {
        Span open = advance().span;
        ast::Expr inner = [&] {
            StructLitGuard guard(*this, true);
            return parseExpr();
        }();
        expectParen(open, "')'");
        return inner;
    }
    case TokenKind::KwCast: {
        uint32_t begin = current().span.begin;
        advance();
        if (!expect(TokenKind::LParen, "'(' after 'cast'"))
            return errorExpr();
        auto target = parseType();
        if (!target)
            return errorExpr();
        if (!expect(TokenKind::Comma, "',' between cast type and value"))
            return errorExpr();
        ast::Expr value = [&] {
            StructLitGuard guard(*this, true);
            return parseExpr();
        }();
        expect(TokenKind::RParen, "')' at end of cast");
        auto targetPtr = std::make_unique<ast::TypeExpr>(std::move(*target));
        return ast::Expr{spanFrom(begin),
                         ast::CastExpr{std::move(targetPtr), box(std::move(value))}};
    }
    case TokenKind::KwSizeof: {
        uint32_t begin = current().span.begin;
        advance();
        if (!expect(TokenKind::LParen, "'(' after 'sizeof'"))
            return errorExpr();
        auto target = parseType();
        if (!target)
            return errorExpr();
        expect(TokenKind::RParen, "')' at end of sizeof");
        auto targetPtr = std::make_unique<ast::TypeExpr>(std::move(*target));
        return ast::Expr{spanFrom(begin), ast::SizeOfExpr{std::move(targetPtr)}};
    }
    case TokenKind::Star: {
        // '*' has no prefix meaning; read it as the dereference it was meant to be.
        std::string pointer =
            peek(1).kind == TokenKind::Identifier ? text(peek(1)) : std::string("p");
        errorAtCurrent("dereference is written after the pointer, not before",
                       DiagCode::ForeignSyntax, "write '" + pointer + "^'");
        advance();
        return parseUnary();
    }
    default:
        errorAtCurrent("expected expression, found " + describe(current().kind));
        return errorExpr();
    }
}

ast::Expr Parser::errorExpr() {
    Span span = current().span;
    switch (current().kind) {
    case TokenKind::Terminator:
    case TokenKind::RBrace:
    case TokenKind::RParen:
    case TokenKind::RBracket:
    case TokenKind::Comma:
    case TokenKind::Eof:
        break; // recovery tokens: leave for the caller
    default:
        advance(); // consume the offender so loops make progress
        break;
    }
    return ast::Expr{span, ast::IntLitExpr{0}};
}

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

std::optional<ast::TypeExpr> Parser::parseType() {
    uint32_t begin = current().span.begin;
    auto type = parseTypeCore();
    if (!type)
        return std::nullopt;

    // Neither token can follow a type, so these are C declarators: 'i32*', 'i32[4]'.
    while (check(TokenKind::Star) || check(TokenKind::LBracket)) {
        std::string element(sm_.text(type->span));
        if (match(TokenKind::Star)) {
            errorAt(DiagCode::ForeignSyntax, spanFrom(begin),
                    "'^' comes before the type in a pointer type", "write '^" + element + "'");
        } else {
            skipUntil(
                {TokenKind::RBracket, TokenKind::Terminator, TokenKind::RBrace, TokenKind::Eof});
            match(TokenKind::RBracket);
            std::string suffix(sm_.text(Span{file_, type->span.end, previous().span.end}));
            errorAt(DiagCode::ForeignSyntax, spanFrom(begin),
                    "the size comes before the element type in an array type",
                    "write '" + suffix + element + "'");
        }
        type->span = spanFrom(begin);
    }
    return type;
}

std::optional<ast::TypeExpr> Parser::parseTypeCore() {
    uint32_t begin = current().span.begin;

    if (isPrimitiveTypeKw(current().kind)) {
        Token token = advance();
        return ast::TypeExpr{token.span, ast::PrimitiveType{token.kind}};
    }
    if (check(TokenKind::Identifier)) {
        Token token = advance();
        if (match(TokenKind::Dot)) {
            auto member = expectIdentifier("type name after '.'");
            if (!member)
                return std::nullopt;
            return ast::TypeExpr{spanFrom(begin),
                                 ast::NamedType{text(token), text(*member)}};
        }
        return ast::TypeExpr{token.span, ast::NamedType{"", text(token)}};
    }
    if (check(TokenKind::Caret)) {
        advance();
        auto pointee = parseType();
        if (!pointee)
            return std::nullopt;
        auto ptr = std::make_unique<ast::TypeExpr>(std::move(*pointee));
        return ast::TypeExpr{spanFrom(begin), ast::PointerType{std::move(ptr)}};
    }
    if (check(TokenKind::LBracket)) {
        advance();
        if (match(TokenKind::RBracket)) {
            auto element = parseType();
            if (!element)
                return std::nullopt;
            auto elem = std::make_unique<ast::TypeExpr>(std::move(*element));
            return ast::TypeExpr{spanFrom(begin), ast::SliceType{std::move(elem)}};
        }
        ast::Expr size = [&] {
            StructLitGuard guard(*this, true);
            return parseExpr();
        }();
        if (!expect(TokenKind::RBracket, "']' after array size"))
            return std::nullopt;
        auto element = parseType();
        if (!element)
            return std::nullopt;
        auto elem = std::make_unique<ast::TypeExpr>(std::move(*element));
        return ast::TypeExpr{spanFrom(begin),
                             ast::ArrayType{box(std::move(size)), std::move(elem)}};
    }
    if (check(TokenKind::KwFn)) {
        advance();
        if (!expect(TokenKind::LParen, "'(' in function type"))
            return std::nullopt;
        ast::FnType fnType;
        if (!check(TokenKind::RParen)) {
            while (true) {
                auto param = parseType();
                if (!param)
                    return std::nullopt;
                fnType.params.push_back(std::move(*param));
                if (match(TokenKind::Comma)) {
                    if (check(TokenKind::RParen))
                        break; // trailing comma
                    continue;
                }
                break;
            }
        }
        if (!expect(TokenKind::RParen, "')' in function type"))
            return std::nullopt;
        if (match(TokenKind::Arrow)) {
            auto ret = parseType();
            if (!ret)
                return std::nullopt;
            fnType.returnType = std::make_unique<ast::TypeExpr>(std::move(*ret));
        }
        return ast::TypeExpr{spanFrom(begin), std::move(fnType)};
    }

    if (check(TokenKind::Star) || check(TokenKind::Amp)) {
        std::string pointee = peek(1).kind == TokenKind::Eof ? "" : text(peek(1));
        errorAtCurrent("pointer types are written with '^'", DiagCode::ForeignSyntax,
                       "write '^" + pointee + "'");
        advance();
        return parseTypeCore();
    }

    errorAtCurrent("expected a type, found " + describe(current().kind));
    return std::nullopt;
}

} // namespace anvil
