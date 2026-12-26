#pragma once

// anvil doc: a browsable reference from doc comments (D-0037). A doc comment is the run
// of '#' lines directly above a declaration, so it needs no syntax of its own.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace anvil::tool {

/// Modules listed together, such as the project's own or the standard library's.
struct DocGroup {
    std::string heading;
    std::vector<std::filesystem::path> files;
};

/// Renders every module as one self-contained HTML page with a search box. Returns
/// nullopt, with the reasons in `errors`, when a file does not parse.
std::optional<std::string> renderDocs(const std::string& title, const std::vector<DocGroup>& groups,
                                      std::string& errors);

} // namespace anvil::tool
