#pragma once

// How the tools learn about Anvil source: they ask `anvilc1`, the compiler written in
// Anvil, with `anvilc1 query` (D-0046). The answers are described in self-host/query.anv.

#include "json.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::tool {

/// Where the compiler is: $ANVILC, or `anvilc1` next to this program or on PATH. Empty if
/// there is none.
std::string findCompiler();

/// What to say then.
extern const char* const NoCompiler;

/// Makes the compiler look for modules in `dirs` first, then where ANVIL_PATH said when
/// this program started.
void useSearchPath(const std::vector<std::filesystem::path>& dirs);

/// Contents to use for a file instead of its own, such as an unsaved editor buffer.
struct Overlay {
    std::filesystem::path file;
    std::filesystem::path contents; // the file that has them
};

/// The answer to `anvilc1 query <kind> <file>`. nullopt, with the reason in `error`, if
/// the compiler could not be run or did not survive the question.
std::optional<Json> ask(const std::string& kind, const std::filesystem::path& file,
                        std::string& error, const std::vector<Overlay>& overlays = {},
                        std::optional<uint32_t> at = std::nullopt);

inline bool hasErrors(const Json& answer) {
    return !answer["diagnostics"].array().empty();
}

/// The errors in an answer as the compiler prints them, without their number.
std::string errorText(const Json& answer);

/// "2 errors generated.", or nothing for none.
std::string errorTotal(size_t count);

/// A directory for files that only the compiler should read, deleted with this object.
class TemporaryDir {
  public:
    TemporaryDir();
    ~TemporaryDir() { remove(); }
    TemporaryDir(const TemporaryDir&) = delete;
    TemporaryDir& operator=(const TemporaryDir&) = delete;

    /// Writes a file in it and returns where that is; an empty path if that failed.
    std::filesystem::path write(const std::string& name, const std::string& text) const;
    void remove();

  private:
    std::filesystem::path path_; // empty if there is none
};

/// [begin, end]
struct Range {
    uint32_t begin = 0;
    uint32_t end = 0;

    Range() = default;
    explicit Range(const Json& json)
        : begin(uint32_t(json.at(0).number())), end(uint32_t(json.at(1).number())) {}

    /// The part of `text` it covers.
    std::string_view of(std::string_view text) const {
        size_t from = begin < text.size() ? begin : text.size();
        return text.substr(from, end > from ? end - from : 0);
    }
};

/// One of an outline's tokens.
struct Token {
    Range range;
    std::string kind; // "Identifier", "KwFn", "LBrace", ... as in `--emit=tokens`

    bool is(std::string_view name) const { return kind == name; }
};

std::vector<Token> tokensOf(const Json& outline);

} // namespace anvil::tool
