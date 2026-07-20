#pragma once

// S-expression pretty-printer for the AST. This is the golden format parser
// tests compare against, so its output is deterministic: types and expressions
// print on one line; blocks, control flow, and declarations print one child
// per line with two-space indentation.

#include "anvil/ast/ast.hpp"

#include <string>

namespace anvil::ast {

std::string print(const SourceFile& file);
std::string print(const Decl& decl);
std::string print(const Stmt& stmt);
std::string print(const Expr& expr);
std::string print(const TypeExpr& type);

} // namespace anvil::ast
