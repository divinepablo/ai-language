#include "anvil/sema/type.hpp"

namespace anvil::sema {

const Type::Field* Type::findField(const std::string& fieldName) const {
    for (const Field& field : fields)
        if (field.name == fieldName)
            return &field;
    return nullptr;
}

const Type::Case* Type::findCase(const std::string& caseName) const {
    for (const Case& c : cases)
        if (c.name == caseName)
            return &c;
    return nullptr;
}

bool isInteger(const Type* type) {
    if (type->kind != Type::Kind::Prim)
        return false;
    switch (type->prim) {
    case PrimKind::I8:
    case PrimKind::I16:
    case PrimKind::I32:
    case PrimKind::I64:
    case PrimKind::U8:
    case PrimKind::U16:
    case PrimKind::U32:
    case PrimKind::U64:
    case PrimKind::Usize:
    case PrimKind::Isize:
        return true;
    default:
        return false;
    }
}

bool isSignedInteger(const Type* type) {
    if (type->kind != Type::Kind::Prim)
        return false;
    switch (type->prim) {
    case PrimKind::I8:
    case PrimKind::I16:
    case PrimKind::I32:
    case PrimKind::I64:
    case PrimKind::Isize:
        return true;
    default:
        return false;
    }
}

bool isFloat(const Type* type) {
    return type->kind == Type::Kind::Prim &&
           (type->prim == PrimKind::F32 || type->prim == PrimKind::F64);
}

bool isNumeric(const Type* type) { return isInteger(type) || isFloat(type); }

bool isBool(const Type* type) {
    return type->kind == Type::Kind::Prim && type->prim == PrimKind::Bool;
}

std::string typeToString(const Type* type, const TypeNames& names) {
    switch (type->kind) {
    case Type::Kind::Prim:
        switch (type->prim) {
        case PrimKind::I8: return "i8";
        case PrimKind::I16: return "i16";
        case PrimKind::I32: return "i32";
        case PrimKind::I64: return "i64";
        case PrimKind::U8: return "u8";
        case PrimKind::U16: return "u16";
        case PrimKind::U32: return "u32";
        case PrimKind::U64: return "u64";
        case PrimKind::F32: return "f32";
        case PrimKind::F64: return "f64";
        case PrimKind::Bool: return "bool";
        case PrimKind::Usize: return "usize";
        case PrimKind::Isize: return "isize";
        }
        return "?";
    case Type::Kind::Pointer:
        return "^" + typeToString(type->element, names);
    case Type::Kind::Array:
        return "[" + std::to_string(type->arraySize) + "]" + typeToString(type->element, names);
    case Type::Kind::Slice:
        return "[]" + typeToString(type->element, names);
    case Type::Kind::Fn: {
        std::string out = "fn(";
        for (size_t i = 0; i < type->fnParams.size(); ++i) {
            if (i > 0)
                out += ", ";
            out += typeToString(type->fnParams[i], names);
        }
        out += ")";
        if (!type->fnReturn->isVoid())
            out += " -> " + typeToString(type->fnReturn, names);
        return out;
    }
    case Type::Kind::Struct:
    case Type::Kind::Choice:
        if (auto found = names.find(type); found != names.end())
            return found->second;
        return type->name;
    case Type::Kind::Void:
        return "void";
    case Type::Kind::Error:
        return "<error>";
    }
    return "?";
}

TypeContext::TypeContext() {
    for (int i = 0; i <= static_cast<int>(PrimKind::Isize); ++i) {
        Type* t = fresh();
        t->kind = Type::Kind::Prim;
        t->prim = static_cast<PrimKind>(i);
        prims_[i] = t;
    }
    void_ = fresh();
    void_->kind = Type::Kind::Void;
    error_ = fresh();
    error_->kind = Type::Kind::Error;
}

Type* TypeContext::fresh() {
    storage_.emplace_back();
    return &storage_.back();
}

const Type* TypeContext::prim(PrimKind kind) const { return prims_[static_cast<int>(kind)]; }

const Type* TypeContext::pointerTo(const Type* pointee) {
    auto it = pointers_.find(pointee);
    if (it != pointers_.end())
        return it->second;
    Type* t = fresh();
    t->kind = Type::Kind::Pointer;
    t->element = pointee;
    pointers_[pointee] = t;
    return t;
}

const Type* TypeContext::arrayOf(const Type* element, uint64_t size) {
    auto key = std::make_pair(element, size);
    auto it = arrays_.find(key);
    if (it != arrays_.end())
        return it->second;
    Type* t = fresh();
    t->kind = Type::Kind::Array;
    t->element = element;
    t->arraySize = size;
    arrays_[key] = t;
    return t;
}

const Type* TypeContext::sliceOf(const Type* element) {
    auto it = slices_.find(element);
    if (it != slices_.end())
        return it->second;
    Type* t = fresh();
    t->kind = Type::Kind::Slice;
    t->element = element;
    slices_[element] = t;
    return t;
}

const Type* TypeContext::fnType(std::vector<const Type*> params, const Type* returnType) {
    std::vector<const Type*> key = params;
    key.push_back(returnType);
    auto it = fnTypes_.find(key);
    if (it != fnTypes_.end())
        return it->second;
    Type* t = fresh();
    t->kind = Type::Kind::Fn;
    t->fnParams = std::move(params);
    t->fnReturn = returnType;
    fnTypes_[std::move(key)] = t;
    return t;
}

Type* TypeContext::declareStruct(const ast::StructDecl* decl, std::string name) {
    Type* t = fresh();
    t->kind = Type::Kind::Struct;
    t->structDecl = decl;
    if (decl)
        t->span = decl->nameSpan;
    t->name = std::move(name);
    return t;
}

Type* TypeContext::declareChoice(const ast::ChoiceDecl* decl, std::string name) {
    Type* t = fresh();
    t->kind = Type::Kind::Choice;
    t->choiceDecl = decl;
    if (decl)
        t->span = decl->nameSpan;
    t->name = std::move(name);
    return t;
}

Type* TypeContext::anonymousStruct(std::string name) {
    Type* t = fresh();
    t->kind = Type::Kind::Struct;
    t->name = std::move(name);
    return t;
}

} // namespace anvil::sema
