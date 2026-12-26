#pragma once

// Anvil's semantic type representation. Types are interned in a TypeContext, so
// two structurally identical types are the same pointer and type equality is
// pointer equality. Struct/choice types are nominal: one Type per declaration,
// with member info filled in during sema's resolution pass.

#include "anvil/ast/ast.hpp"
#include "anvil/diagnostics/span.hpp"

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace anvil::sema {

enum class PrimKind { I8, I16, I32, I64, U8, U16, U32, U64, F32, F64, Bool, Usize, Isize };

struct Type {
    enum class Kind { Prim, Pointer, Array, Slice, Fn, Struct, Choice, Void, Error };

    struct Field {
        std::string name;
        Span span;
        const Type* type = nullptr;
    };
    struct Case {
        std::string name;
        Span span;
        std::vector<Field> fields;
        const Type* payloadStruct = nullptr; // anonymous struct of `fields`; null when empty
    };

    Kind kind = Kind::Error;
    PrimKind prim = PrimKind::I32;      // Kind::Prim
    const Type* element = nullptr;      // Pointer (pointee), Array/Slice (element)
    uint64_t arraySize = 0;             // Kind::Array
    std::vector<const Type*> fnParams;  // Kind::Fn
    const Type* fnReturn = nullptr;     // Kind::Fn (the Void type when none)
    std::string name;                   // Struct/Choice nominal name
    Span span;                          // Struct/Choice: the name in the declaration
    const ast::StructDecl* structDecl = nullptr;
    std::vector<Field> fields;          // Kind::Struct (filled during sema)
    const ast::ChoiceDecl* choiceDecl = nullptr;
    std::vector<Case> cases;            // Kind::Choice (filled during sema)

    bool isError() const { return kind == Kind::Error; }
    bool isVoid() const { return kind == Kind::Void; }
    const Field* findField(const std::string& fieldName) const;
    const Case* findCase(const std::string& caseName) const;
};

bool isInteger(const Type* type);
bool isSignedInteger(const Type* type);
bool isFloat(const Type* type);
bool isNumeric(const Type* type); // integer or float
bool isBool(const Type* type);

/// Names to print instead of the declared ones, for some structs and choices.
using TypeNames = std::unordered_map<const Type*, std::string>;

/// Renders a type the way a user would write it ("^i32", "[4]u8", "fn(i32) -> bool").
std::string typeToString(const Type* type, const TypeNames& names = {});

class TypeContext {
public:
    TypeContext();
    TypeContext(TypeContext&&) = default;
    TypeContext& operator=(TypeContext&&) = default;

    const Type* prim(PrimKind kind) const;
    const Type* boolType() const { return prim(PrimKind::Bool); }
    const Type* voidType() const { return void_; }
    const Type* errorType() const { return error_; }

    const Type* pointerTo(const Type* pointee);
    const Type* arrayOf(const Type* element, uint64_t size);
    const Type* sliceOf(const Type* element);
    const Type* fnType(std::vector<const Type*> params, const Type* returnType);

    Type* declareStruct(const ast::StructDecl* decl, std::string name);
    Type* declareChoice(const ast::ChoiceDecl* decl, std::string name);
    /// Compiler-synthesized struct with no declaration (choice case payloads).
    Type* anonymousStruct(std::string name);

private:
    Type* fresh();
    std::deque<Type> storage_; // deque: element addresses stay stable
    Type* prims_[13] = {};
    Type* void_ = nullptr;
    Type* error_ = nullptr;
    std::map<const Type*, Type*> pointers_;
    std::map<std::pair<const Type*, uint64_t>, Type*> arrays_;
    std::map<const Type*, Type*> slices_;
    std::map<std::vector<const Type*>, Type*> fnTypes_; // params + [return] as key
};

} // namespace anvil::sema
