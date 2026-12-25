#pragma once

#include "anvil/diagnostics/span.hpp"

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

namespace anvil {

// Every token kind, with its display name for diagnostics: keywords and operators show
// their spelling; open classes show a description. See LANGUAGE_REFERENCE.md §2.
// clang-format off
#define ANVIL_TOKEN_KINDS(X)                                                            \
    X(Eof,        "end of file")                                                        \
    X(Terminator, "end of statement")                                                   \
    X(Identifier, "identifier")                                                         \
    X(IntLit,     "integer literal")                                                    \
    X(FloatLit,   "float literal")                                                      \
    X(StringLit,  "string literal")                                                     \
    X(CharLit,    "character literal")                                                  \
    /* keywords */                                                                      \
    X(KwModule, "module")  X(KwUse, "use")        X(KwFn, "fn")         X(KwStruct, "struct") \
    X(KwChoice, "choice")  X(KwExtern, "extern")  X(KwReturn, "return") X(KwIf, "if")   \
    X(KwElse, "else")      X(KwWhile, "while")    X(KwFor, "for")       X(KwIn, "in")   \
    X(KwMatch, "match")    X(KwBreak, "break")    X(KwContinue, "continue")             \
    X(KwTrue, "true")      X(KwFalse, "false")    X(KwCast, "cast")                     \
    X(KwSizeof, "sizeof")                                                               \
    /* primitive type keywords */                                                       \
    X(KwI8, "i8")   X(KwI16, "i16") X(KwI32, "i32")     X(KwI64, "i64")                 \
    X(KwU8, "u8")   X(KwU16, "u16") X(KwU32, "u32")     X(KwU64, "u64")                 \
    X(KwF32, "f32") X(KwF64, "f64") X(KwBool, "bool")                                   \
    X(KwUsize, "usize")             X(KwIsize, "isize")                                 \
    /* operators and punctuation */                                                     \
    X(Colon, ":")   X(ColonEq, ":=")  X(ColonColon, "::") X(Assign, "=")  X(Arrow, "->")\
    X(DotDot, "..") X(Dot, ".")       X(Comma, ",")                                     \
    X(Plus, "+")    X(Minus, "-")     X(Star, "*")        X(Slash, "/")   X(Percent, "%")\
    X(PlusEq, "+=") X(MinusEq, "-=")  X(StarEq, "*=")     X(SlashEq, "/=") X(PercentEq, "%=")\
    X(EqEq, "==")   X(NotEq, "!=")    X(Lt, "<")          X(LtEq, "<=")   X(Gt, ">")    \
    X(GtEq, ">=")                                                                       \
    X(AndAnd, "&&") X(OrOr, "||")     X(Bang, "!")                                      \
    X(Amp, "&")     X(Pipe, "|")      X(Tilde, "~")       X(Shl, "<<")    X(Shr, ">>")  \
    X(AmpEq, "&=")  X(PipeEq, "|=")   X(TildeEq, "~=")    X(ShlEq, "<<=") X(ShrEq, ">>=")\
    X(Caret, "^")                                                                       \
    X(LParen, "(")  X(RParen, ")")    X(LBracket, "[")    X(RBracket, "]")              \
    X(LBrace, "{")  X(RBrace, "}")
// clang-format on

enum class TokenKind : uint8_t {
#define X(name, display) name,
    ANVIL_TOKEN_KINDS(X)
#undef X
};

/// Display name used in diagnostics ("identifier", ":=", "end of statement", ...).
std::string_view tokenKindName(TokenKind kind);

/// If `text` spells a keyword (including primitive type names), its kind.
std::optional<TokenKind> keywordKind(std::string_view text);

/// For readable test failures and the token dumper.
std::ostream& operator<<(std::ostream& os, TokenKind kind);

struct Token {
    TokenKind kind = TokenKind::Eof;
    Span span;

    // Payloads (valid depending on kind):
    uint64_t intValue = 0;      // IntLit value; CharLit code unit
    double floatValue = 0.0;    // FloatLit value
    std::string stringValue;    // StringLit contents with escapes resolved

    bool is(TokenKind k) const { return kind == k; }
};

} // namespace anvil
