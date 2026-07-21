#pragma once

// Textual MIR, used by --emit=mir and as the golden format for lowering tests.

#include "anvil/mir/mir.hpp"

#include <string>

namespace anvil::mir {

std::string print(const Module& module);
std::string print(const Function& function);

} // namespace anvil::mir
