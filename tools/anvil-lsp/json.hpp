#pragma once

// Just enough JSON for the language server protocol: a value type, a parser that
// rejects malformed input, and a compact writer.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace anvil::lsp {

class Json {
  public:
    using Array = std::vector<Json>;
    using Object = std::map<std::string, Json>;

    Json() = default; // null
    Json(bool value) : value_(value) {}
    Json(int value) : value_(double(value)) {}
    Json(uint32_t value) : value_(double(value)) {}
    Json(double value) : value_(value) {}
    Json(const char* value) : value_(std::string(value)) {}
    Json(std::string value) : value_(std::move(value)) {}
    Json(Array value) : value_(std::move(value)) {}
    Json(Object value) : value_(std::move(value)) {}

    /// Returns nullopt unless `text` is exactly one JSON value.
    static std::optional<Json> parse(std::string_view text);
    std::string dump() const;

    bool isNull() const { return std::holds_alternative<std::monostate>(value_); }

    // Reading never fails: a missing or mistyped value reads as null, "", 0 or empty,
    // so handling a malformed request needs no checks at every step.
    const Json& operator[](const std::string& key) const;
    const std::string& str() const;
    double number() const;
    const Array& array() const;

  private:
    void write(std::string& out) const;

    std::variant<std::monostate, bool, double, std::string, Array, Object> value_;
};

} // namespace anvil::lsp
