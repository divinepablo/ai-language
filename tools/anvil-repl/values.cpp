#include "values.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace anvil::repl {

using sema::PrimKind;
using sema::Type;

namespace {

constexpr uint64_t MaxElements = 32;
constexpr uint64_t MaxText = 400;

struct Layout {
    uint64_t size;
    uint64_t align;
};

uint64_t alignTo(uint64_t offset, uint64_t align) {
    return (offset + align - 1) / align * align;
}

// The host's own layout rules, which are the ones the backend used for this code: C's,
// with a choice being { i32 tag, payload in 8-byte words } (D-0017).
Layout layoutOf(const Type* type);

Layout layoutOf(const std::vector<Type::Field>& fields) {
    Layout out{0, 1};
    for (const Type::Field& field : fields) {
        Layout part = layoutOf(field.type);
        out.size = alignTo(out.size, part.align) + part.size;
        out.align = std::max(out.align, part.align);
    }
    out.size = alignTo(out.size, out.align);
    return out;
}

Layout layoutOf(const Type* type) {
    switch (type->kind) {
    case Type::Kind::Prim:
        switch (type->prim) {
        case PrimKind::I8:
        case PrimKind::U8:
        case PrimKind::Bool:
            return {1, 1};
        case PrimKind::I16:
        case PrimKind::U16:
            return {2, 2};
        case PrimKind::I32:
        case PrimKind::U32:
        case PrimKind::F32:
            return {4, 4};
        case PrimKind::I64:
        case PrimKind::U64:
        case PrimKind::F64:
            return {8, 8};
        case PrimKind::Usize:
        case PrimKind::Isize:
            return {sizeof(void*), sizeof(void*)};
        }
        return {4, 4};
    case Type::Kind::Array: {
        Layout element = layoutOf(type->element);
        return {element.size * type->arraySize, element.align};
    }
    case Type::Kind::Slice:
        return {2 * sizeof(void*), sizeof(void*)};
    case Type::Kind::Struct:
        return layoutOf(type->fields);
    case Type::Kind::Choice: {
        uint64_t payload = 0;
        for (const Type::Case& c : type->cases)
            payload = std::max(payload, layoutOf(c.fields).size);
        return payload == 0 ? Layout{4, 4} : Layout{8 + alignTo(payload, 8), 8};
    }
    default:
        return {sizeof(void*), sizeof(void*)};
    }
}

template <class T> T read(const void* data) {
    T value;
    std::memcpy(&value, data, sizeof value);
    return value;
}

std::string hex(const void* data) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "0x%llx",
                  static_cast<unsigned long long>(read<uintptr_t>(data)));
    return buffer;
}

std::string number(double value) {
    char buffer[40];
    // The shortest text that reads back as the same number.
    for (int digits = 6; digits <= 17; ++digits) {
        std::snprintf(buffer, sizeof buffer, "%.*g", digits, value);
        if (std::strtod(buffer, nullptr) == value)
            break;
    }
    std::string text = buffer;
    return text.find_first_of(".en") == std::string::npos ? text + ".0" : text;
}

std::string primitive(const void* data, PrimKind kind) {
    switch (kind) {
    case PrimKind::I8:
        return std::to_string(read<int8_t>(data));
    case PrimKind::I16:
        return std::to_string(read<int16_t>(data));
    case PrimKind::I32:
        return std::to_string(read<int32_t>(data));
    case PrimKind::I64:
        return std::to_string(read<int64_t>(data));
    case PrimKind::U8:
        return std::to_string(read<uint8_t>(data));
    case PrimKind::U16:
        return std::to_string(read<uint16_t>(data));
    case PrimKind::U32:
        return std::to_string(read<uint32_t>(data));
    case PrimKind::U64:
        return std::to_string(read<uint64_t>(data));
    case PrimKind::Usize:
        return std::to_string(read<uintptr_t>(data));
    case PrimKind::Isize:
        return std::to_string(read<intptr_t>(data));
    case PrimKind::F32: {
        char buffer[40];
        std::snprintf(buffer, sizeof buffer, "%.7g", double(read<float>(data)));
        std::string text = buffer;
        return text.find_first_of(".en") == std::string::npos ? text + ".0" : text;
    }
    case PrimKind::F64:
        return number(read<double>(data));
    case PrimKind::Bool:
        return read<uint8_t>(data) & 1 ? "true" : "false";
    }
    return "?";
}

std::string text(const char* data, uint64_t length) {
    std::string out = "\"";
    for (uint64_t i = 0; i < std::min(length, MaxText); ++i) {
        char c = data[i];
        if (c == '"' || c == '\\')
            out += '\\';
        if (c == '\n') {
            out += "\\n";
        } else if (static_cast<unsigned char>(c) < 0x20) {
            char buffer[8];
            std::snprintf(buffer, sizeof buffer, "\\x%02X", c);
            out += buffer;
        } else {
            out += c;
        }
    }
    return out + (length > MaxText ? "\"..." : "\"");
}

std::string elements(const char* data, const Type* element, uint64_t count) {
    std::string out = "[";
    uint64_t stride = layoutOf(element).size;
    for (uint64_t i = 0; i < std::min(count, MaxElements); ++i)
        out += (i ? ", " : "") + formatValue(data + i * stride, element);
    return out + (count > MaxElements ? ", ...]" : "]");
}

/// "x: 1, y: 2", or without the names.
std::string members(const char* data, const std::vector<Type::Field>& fields, bool named) {
    std::string out;
    uint64_t offset = 0;
    for (const Type::Field& field : fields) {
        Layout part = layoutOf(field.type);
        offset = alignTo(offset, part.align);
        out += (out.empty() ? "" : ", ") + (named ? field.name + ": " : "") +
               formatValue(data + offset, field.type);
        offset += part.size;
    }
    return out;
}

} // namespace

std::string formatValue(const void* data, const Type* type) {
    const char* bytes = static_cast<const char*>(data);
    switch (type->kind) {
    case Type::Kind::Prim:
        return primitive(data, type->prim);
    case Type::Kind::Array:
        return elements(bytes, type->element, type->arraySize);
    case Type::Kind::Slice: {
        const char* start = read<const char*>(bytes);
        uint64_t length = read<uintptr_t>(bytes + sizeof(void*));
        bool isStr = type->element->kind == Type::Kind::Prim && type->element->prim == PrimKind::U8;
        return isStr ? text(start, length) : elements(start, type->element, length);
    }
    case Type::Kind::Struct:
        return type->name + "{ " + members(bytes, type->fields, true) + " }";
    case Type::Kind::Choice: {
        uint32_t tag = read<uint32_t>(data);
        if (tag >= type->cases.size())
            return type->name + ".<invalid case " + std::to_string(tag) + ">";
        const Type::Case& c = type->cases[tag];
        std::string name = type->name + "." + c.name;
        return c.fields.empty() ? name : name + "(" + members(bytes + 8, c.fields, false) + ")";
    }
    default:
        return hex(data); // pointers and functions
    }
}

} // namespace anvil::repl
