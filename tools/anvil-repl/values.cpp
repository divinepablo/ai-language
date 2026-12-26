#include "values.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace anvil::repl {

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

Layout layoutOf(const std::vector<Field>& fields) {
    Layout out{0, 1};
    for (const Field& field : fields) {
        Layout part = layoutOf(field.type);
        out.size = alignTo(out.size, part.align) + part.size;
        out.align = std::max(out.align, part.align);
    }
    out.size = alignTo(out.size, out.align);
    return out;
}

Layout layoutOf(const Type* type) {
    switch (type->kind) {
    case Type::Kind::Primitive: {
        const std::string& name = type->name;
        uint64_t size = name == "bool" ? 1
                        : name == "usize" || name == "isize"
                            ? sizeof(void*)
                            : std::strtoul(name.c_str() + 1, nullptr, 10) / 8; // "i32"
        return {size, size};
    }
    case Type::Kind::Array: {
        Layout element = layoutOf(type->element);
        return {element.size * type->size, element.align};
    }
    case Type::Kind::Slice:
        return {2 * sizeof(void*), sizeof(void*)};
    case Type::Kind::Struct:
        return layoutOf(type->fields);
    case Type::Kind::Choice: {
        uint64_t payload = 0;
        for (const Case& c : type->cases)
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

std::string primitive(const void* data, const std::string& name) {
    if (name == "bool")
        return read<uint8_t>(data) & 1 ? "true" : "false";
    if (name == "i8")
        return std::to_string(read<int8_t>(data));
    if (name == "i16")
        return std::to_string(read<int16_t>(data));
    if (name == "i32")
        return std::to_string(read<int32_t>(data));
    if (name == "i64")
        return std::to_string(read<int64_t>(data));
    if (name == "u8")
        return std::to_string(read<uint8_t>(data));
    if (name == "u16")
        return std::to_string(read<uint16_t>(data));
    if (name == "u32")
        return std::to_string(read<uint32_t>(data));
    if (name == "u64")
        return std::to_string(read<uint64_t>(data));
    if (name == "usize")
        return std::to_string(read<uintptr_t>(data));
    if (name == "isize")
        return std::to_string(read<intptr_t>(data));
    if (name == "f64")
        return number(read<double>(data));
    if (name == "f32") {
        char buffer[40];
        std::snprintf(buffer, sizeof buffer, "%.7g", double(read<float>(data)));
        std::string text = buffer;
        return text.find_first_of(".en") == std::string::npos ? text + ".0" : text;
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
std::string members(const char* data, const std::vector<Field>& fields, bool named) {
    std::string out;
    uint64_t offset = 0;
    for (const Field& field : fields) {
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
    case Type::Kind::Primitive:
        return primitive(data, type->name);
    case Type::Kind::Array:
        return elements(bytes, type->element, type->size);
    case Type::Kind::Slice: {
        const char* start = read<const char*>(bytes);
        uint64_t length = read<uintptr_t>(bytes + sizeof(void*));
        return type->isStr() ? text(start, length) : elements(start, type->element, length);
    }
    case Type::Kind::Struct:
        return type->name + "{ " + members(bytes, type->fields, true) + " }";
    case Type::Kind::Choice: {
        uint32_t tag = read<uint32_t>(data);
        if (tag >= type->cases.size())
            return type->name + ".<invalid case " + std::to_string(tag) + ">";
        const Case& c = type->cases[tag];
        std::string name = type->name + "." + c.name;
        return c.fields.empty() ? name : name + "(" + members(bytes + 8, c.fields, false) + ")";
    }
    default:
        return hex(data); // pointers and functions
    }
}

} // namespace anvil::repl
