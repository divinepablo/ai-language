#pragma once

#include "anvil/lexer/token.hpp"

#include <string_view>
#include <vector>

namespace anvil::lsp {

struct KeywordDoc {
    TokenKind kind;
    std::string_view doc; // Markdown
};

/// Every keyword and primitive type, with what an editor shows about it.
const std::vector<KeywordDoc>& keywordDocs();

inline bool isPrimitiveType(TokenKind kind) {
    return kind >= TokenKind::KwI8 && kind <= TokenKind::KwIsize;
}

} // namespace anvil::lsp
