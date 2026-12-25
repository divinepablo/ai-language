#pragma once

// anvil doc: a browsable reference from doc comments (D-0037). A doc comment is the run
// of '#' lines directly above a declaration, so it needs no syntax of its own.

#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace anvil::tool {

/// The doc comment of the declaration at `declaration`, without the '#'s; empty if it
/// has none.
std::string docComment(const SourceManager& sources, Span declaration);

/// Modules listed together, such as the project's own or the standard library's.
struct DocGroup {
    std::string heading;
    std::vector<std::filesystem::path> files;
};

/// Renders every module as one self-contained HTML page with a search box. Returns
/// nullopt, with the reason in `diags`, when a file does not parse.
std::optional<std::string> renderDocs(const std::string& title, const std::vector<DocGroup>& groups,
                                      SourceManager& sources, DiagnosticEngine& diags);

} // namespace anvil::tool
