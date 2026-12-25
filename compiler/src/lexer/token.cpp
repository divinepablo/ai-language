#include "anvil/lexer/token.hpp"

#include <ostream>
#include <unordered_map>

namespace anvil {

std::string_view tokenKindName(TokenKind kind) {
    switch (kind) {
#define X(name, display)                                                                 \
    case TokenKind::name:                                                                \
        return display;
        ANVIL_TOKEN_KINDS(X)
#undef X
    }
    return "unknown";
}

std::optional<TokenKind> keywordKind(std::string_view text) {
    static const std::unordered_map<std::string_view, TokenKind> keywords = {
        {"module", TokenKind::KwModule},     {"use", TokenKind::KwUse},
        {"fn", TokenKind::KwFn},             {"struct", TokenKind::KwStruct},
        {"choice", TokenKind::KwChoice},     {"extern", TokenKind::KwExtern},
        {"return", TokenKind::KwReturn},     {"if", TokenKind::KwIf},
        {"else", TokenKind::KwElse},         {"while", TokenKind::KwWhile},
        {"for", TokenKind::KwFor},           {"in", TokenKind::KwIn},
        {"match", TokenKind::KwMatch},       {"break", TokenKind::KwBreak},
        {"continue", TokenKind::KwContinue}, {"true", TokenKind::KwTrue},
        {"false", TokenKind::KwFalse},       {"cast", TokenKind::KwCast},
        {"sizeof", TokenKind::KwSizeof},
        {"i8", TokenKind::KwI8},
        {"i16", TokenKind::KwI16},           {"i32", TokenKind::KwI32},
        {"i64", TokenKind::KwI64},           {"u8", TokenKind::KwU8},
        {"u16", TokenKind::KwU16},           {"u32", TokenKind::KwU32},
        {"u64", TokenKind::KwU64},           {"f32", TokenKind::KwF32},
        {"f64", TokenKind::KwF64},           {"bool", TokenKind::KwBool},
        {"usize", TokenKind::KwUsize},       {"isize", TokenKind::KwIsize},
    };
    auto it = keywords.find(text);
    if (it == keywords.end())
        return std::nullopt;
    return it->second;
}

std::ostream& operator<<(std::ostream& os, TokenKind kind) {
    switch (kind) {
#define X(name, display)                                                                 \
    case TokenKind::name:                                                                \
        return os << #name;
        ANVIL_TOKEN_KINDS(X)
#undef X
    }
    return os << "TokenKind(?)";
}

} // namespace anvil
