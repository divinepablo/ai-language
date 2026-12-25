#pragma once

#include "anvil/sema/type.hpp"

#include <string>

namespace anvil::repl {

/// Writes the value of `type` stored at `data`, in this process, the way Anvil source
/// would spell it.
std::string formatValue(const void* data, const sema::Type* type);

} // namespace anvil::repl
