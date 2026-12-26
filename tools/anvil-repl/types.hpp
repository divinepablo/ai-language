#pragma once

// The types of a program, from the compiler's answer about its statements.

#include "json.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace anvil::repl {

struct Type;

struct Field {
    std::string name;
    const Type* type;
};

struct Case {
    std::string name;
    std::vector<Field> fields;
};

struct Type {
    enum class Kind { Void, Primitive, Pointer, Array, Slice, Function, Struct, Choice };

    Kind kind = Kind::Void;
    std::string name;              // Primitive, Struct, Choice
    const Type* element = nullptr; // Pointer, Array, Slice
    uint64_t size = 0;             // Array
    std::vector<const Type*> parameters;
    const Type* returns = nullptr;
    size_t file = 0; // where a Struct or Choice is declared; 0 is the program's root
    std::vector<Field> fields;
    std::vector<Case> cases;

    bool isStr() const {
        return kind == Kind::Slice && element->kind == Kind::Primitive && element->name == "u8";
    }
};

/// Reads "types". They point at each other, so the result can be moved but not copied.
std::vector<Type> readTypes(const tool::Json& list);

} // namespace anvil::repl
