#pragma once

// Textual MIR, used by --emit=mir and as the golden format for lowering tests.
//
// With `positions`, the text also says where everything came from, which is all that a
// backend needs for debug info (D-0044). A line for each source file gives its path and
// the length of each of its lines; the program itself is not in the text:
//
//   file f1 "main.anv" 12 1 25 13 2 0
//   type @Point = struct { i32, i32 } !f1:20 x:41 y:52        the names of the fields
//   type @Shape = choice { Box(i32), None() } !f1:70 Box:90 side:94 None:110
//   global @main.count: i32 = 0 !f1:130
//   fn @main() -> i32 { !f1:150
//     slot %0: i32 ; total !180 165-240                       and the scope of the name
//     v1 = const.i32 1 !189
//
// Positions are byte offsets into the file. Each stands behind a " !" at the end of its
// line, and without those and the `file` lines the text is the one without positions.

#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/mir/mir.hpp"

#include <string>

namespace anvil::mir {

std::string print(const Module& module, const SourceManager* positions = nullptr);
std::string print(const Function& function);

} // namespace anvil::mir
