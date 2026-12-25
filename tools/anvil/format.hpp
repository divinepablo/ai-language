#pragma once

// anvil fmt: one canonical layout, no options (D-0033). Works on the compiler's own
// token stream, so it understands exactly the language the compiler does.

#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"

#include <optional>
#include <string>

namespace anvil::tool {

/// Formats a file that parses. Returns nullopt, with the reason in `diags`, when it
/// does not. Line breaks are the author's; everything between tokens is not.
std::optional<std::string> formatSource(SourceManager& sources, FileID file,
                                        DiagnosticEngine& diags);

} // namespace anvil::tool
