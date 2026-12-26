#pragma once

#include <string_view>
#include <vector>

namespace anvil::lsp {

struct KeywordDoc {
    std::string_view word;
    bool isType;
    std::string_view doc; // Markdown
};

/// Every keyword and primitive type, with what an editor shows about it.
const std::vector<KeywordDoc>& keywordDocs();

} // namespace anvil::lsp
