#include "keywords.hpp"

namespace anvil::lsp {

const std::vector<KeywordDoc>& keywordDocs() {
    static const std::vector<KeywordDoc> docs = {
        {"module", false,
                      "Declares which module this file belongs to. Must be the first declaration."
                      "\n```anvil\nmodule geometry\n```"},
        {"use", false, "Imports a module, which is then named by the last part of its path."
                   "\n```anvil\nuse std.io\n```"},
        {"pub", false, "Lets other modules use the declaration it stands in front of. Without it a "
                   "name is private to its module."
                   "\n```anvil\npub area :: fn(w: i32, h: i32) -> i32 {\n    return w * h\n}\n```"},
        {"fn", false, "Function definition, bound with `::`."
                  "\n```anvil\nadd :: fn(a: i32, b: i32) -> i32 {\n    return a + b\n}\n```"},
        {"struct", false, "Nominal product type with C-compatible layout."
                      "\n```anvil\nPoint :: struct {\n    x: i32\n    y: i32\n}\n```"},
        {"choice", false, "Tagged union: one of several cases, each with an optional payload. "
                      "Inspected with `match`."
                      "\n```anvil\nShape :: choice {\n    Circle(radius: f64)\n    Empty\n}\n```"},
        {"extern", false, "Declares a foreign function with the platform's C calling convention."
                      "\n```anvil\nputs :: extern fn(s: ^u8) -> i32\n```"},
        {"return", false, "Returns from the current function, with a value if it declares a type."},
        {"if", false, "Conditional. The condition must be `bool`, and braces are mandatory."},
        {"else", false, "Alternative branch. Must be on the same line as the `}` before it."},
        {"while", false, "Loops while a `bool` condition holds."},
        {"for", false, "Loops over a range that excludes its end."
                   "\n```anvil\nfor i in 0..n {\n    total += i\n}\n```"},
        {"in", false, "Separates the loop variable from the range in a `for` loop."},
        {"match", false, "Dispatches on an integer or `choice` value. A match on integers needs a "
                     "`_` arm; one on a choice must cover every case or have a `_` arm."},
        {"break", false, "Leaves the innermost loop."},
        {"continue", false, "Skips to the next iteration of the innermost loop."},
        {"true", false, "Boolean literal."},
        {"false", false, "Boolean literal."},
        {"cast", false, "The only conversion: `cast(T, value)`. Between numbers, between pointers, "
                    "and between a pointer and `usize`."},
        {"sizeof", false, "Size of a type in bytes, as a `usize`: `sizeof(Point)`."},
        {"i8", true, "Signed 8-bit integer."},
        {"i16", true, "Signed 16-bit integer."},
        {"i32", true, "Signed 32-bit integer. The default type of integer literals."},
        {"i64", true, "Signed 64-bit integer."},
        {"u8", true, "Unsigned 8-bit integer. Also the type of character literals."},
        {"u16", true, "Unsigned 16-bit integer."},
        {"u32", true, "Unsigned 32-bit integer."},
        {"u64", true, "Unsigned 64-bit integer."},
        {"f32", true, "IEEE 754 single-precision float."},
        {"f64", true, "IEEE 754 double-precision float. The default type of float literals."},
        {"bool", true, "`true` or `false`. Conditions must be exactly `bool`."},
        {"usize", true, "Unsigned integer as wide as a pointer."},
        {"isize", true, "Signed integer as wide as a pointer."},
    };
    return docs;
}

} // namespace anvil::lsp
