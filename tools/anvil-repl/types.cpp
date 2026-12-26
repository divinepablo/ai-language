#include "types.hpp"

namespace anvil::repl {

using tool::Json;

namespace {

Type::Kind kindOf(const std::string& name) {
    using K = Type::Kind;
    return name == "primitive"  ? K::Primitive
           : name == "pointer"  ? K::Pointer
           : name == "array"    ? K::Array
           : name == "slice"    ? K::Slice
           : name == "function" ? K::Function
           : name == "struct"   ? K::Struct
           : name == "choice"   ? K::Choice
                                : K::Void;
}

} // namespace

std::vector<Type> readTypes(const Json& list) {
    std::vector<Type> types(list.array().size() + 1); // one, so that there is a first
    auto at = [&](const Json& number) {
        size_t index = size_t(number.number());
        return &types[index < types.size() ? index : 0];
    };
    auto fields = [&](const Json& from) {
        std::vector<Field> out;
        for (const Json& field : from["fields"].array())
            out.push_back({field["name"].str(), at(field["type"])});
        return out;
    };
    for (size_t i = 0; i < list.array().size(); ++i) {
        const Json& from = list.array()[i];
        Type& type = types[i];
        type.kind = kindOf(from["kind"].str());
        type.name = from["name"].str();
        type.element = at(from["element"]);
        type.size = uint64_t(from["size"].number());
        for (const Json& parameter : from["parameters"].array())
            type.parameters.push_back(at(parameter));
        type.returns = at(from["returns"]);
        type.file = size_t(from["file"].number());
        type.fields = fields(from);
        for (const Json& one : from["cases"].array())
            type.cases.push_back({one["name"].str(), fields(one)});
    }
    return types;
}

} // namespace anvil::repl
