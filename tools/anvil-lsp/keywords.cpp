#include "keywords.hpp"

namespace anvil::lsp {

const std::vector<KeywordDoc>& keywordDocs() {
    using K = TokenKind;
    static const std::vector<KeywordDoc> docs = {
        {K::KwModule, "Declares which module this file belongs to. Must be the first declaration."
                      "\n```anvil\nmodule geometry\n```"},
        {K::KwUse, "Imports a module, which is then named by the last part of its path."
                   "\n```anvil\nuse std.io\n```"},
        {K::KwFn, "Function definition, bound with `::`."
                  "\n```anvil\nadd :: fn(a: i32, b: i32) -> i32 {\n    return a + b\n}\n```"},
        {K::KwStruct, "Nominal product type with C-compatible layout."
                      "\n```anvil\nPoint :: struct {\n    x: i32\n    y: i32\n}\n```"},
        {K::KwChoice, "Tagged union: one of several cases, each with an optional payload. "
                      "Inspected with `match`."
                      "\n```anvil\nShape :: choice {\n    Circle(radius: f64)\n    Empty\n}\n```"},
        {K::KwExtern, "Declares a foreign function with the platform's C calling convention."
                      "\n```anvil\nputs :: extern fn(s: ^u8) -> i32\n```"},
        {K::KwReturn, "Returns from the current function, with a value if it declares a type."},
        {K::KwIf, "Conditional. The condition must be `bool`, and braces are mandatory."},
        {K::KwElse, "Alternative branch. Must be on the same line as the `}` before it."},
        {K::KwWhile, "Loops while a `bool` condition holds."},
        {K::KwFor, "Loops over a range that excludes its end."
                   "\n```anvil\nfor i in 0..n {\n    total += i\n}\n```"},
        {K::KwIn, "Separates the loop variable from the range in a `for` loop."},
        {K::KwMatch, "Dispatches on an integer or `choice` value. A match on integers needs a "
                     "`_` arm; one on a choice must cover every case or have a `_` arm."},
        {K::KwBreak, "Leaves the innermost loop."},
        {K::KwContinue, "Skips to the next iteration of the innermost loop."},
        {K::KwTrue, "Boolean literal."},
        {K::KwFalse, "Boolean literal."},
        {K::KwCast, "The only conversion: `cast(T, value)`. Between numbers, between pointers, "
                    "and between a pointer and `usize`."},
        {K::KwSizeof, "Size of a type in bytes, as a `usize`: `sizeof(Point)`."},
        {K::KwI8, "Signed 8-bit integer."},
        {K::KwI16, "Signed 16-bit integer."},
        {K::KwI32, "Signed 32-bit integer. The default type of integer literals."},
        {K::KwI64, "Signed 64-bit integer."},
        {K::KwU8, "Unsigned 8-bit integer. Also the type of character literals."},
        {K::KwU16, "Unsigned 16-bit integer."},
        {K::KwU32, "Unsigned 32-bit integer."},
        {K::KwU64, "Unsigned 64-bit integer."},
        {K::KwF32, "IEEE 754 single-precision float."},
        {K::KwF64, "IEEE 754 double-precision float. The default type of float literals."},
        {K::KwBool, "`true` or `false`. Conditions must be exactly `bool`."},
        {K::KwUsize, "Unsigned integer as wide as a pointer."},
        {K::KwIsize, "Signed integer as wide as a pointer."},
    };
    return docs;
}

} // namespace anvil::lsp
