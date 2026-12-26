#include "json.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>

namespace anvil::tool {

namespace {

class Parser {
  public:
    explicit Parser(std::string_view text) : text_(text) {}

    std::optional<Json> document() {
        auto value = parseValue(0);
        skipSpace();
        if (!value || pos_ != text_.size())
            return std::nullopt;
        return value;
    }

  private:
    static constexpr int MaxDepth = 256;

    void skipSpace() {
        while (pos_ < text_.size() && (text_[pos_] == ' ' || text_[pos_] == '\t' ||
                                       text_[pos_] == '\n' || text_[pos_] == '\r'))
            ++pos_;
    }

    bool take(char c) {
        skipSpace();
        if (pos_ >= text_.size() || text_[pos_] != c)
            return false;
        ++pos_;
        return true;
    }

    bool takeWord(std::string_view word) {
        if (text_.substr(pos_, word.size()) != word)
            return false;
        pos_ += word.size();
        return true;
    }

    std::optional<Json> parseValue(int depth) {
        skipSpace();
        if (pos_ >= text_.size() || depth > MaxDepth)
            return std::nullopt;
        switch (text_[pos_]) {
        case '{':
            return parseObject(depth);
        case '[':
            return parseArray(depth);
        case '"': {
            auto text = parseString();
            return text ? std::optional<Json>(std::move(*text)) : std::nullopt;
        }
        case 't':
            return takeWord("true") ? std::optional<Json>(true) : std::nullopt;
        case 'f':
            return takeWord("false") ? std::optional<Json>(false) : std::nullopt;
        case 'n':
            return takeWord("null") ? std::optional<Json>(Json()) : std::nullopt;
        default:
            return parseNumber();
        }
    }

    std::optional<Json> parseNumber() {
        double value = 0;
        auto [end, error] =
            std::from_chars(text_.data() + pos_, text_.data() + text_.size(), value);
        if (error != std::errc())
            return std::nullopt;
        pos_ = size_t(end - text_.data());
        return Json(value);
    }

    std::optional<uint32_t> parseHex4() {
        uint32_t value = 0;
        if (pos_ + 4 > text_.size())
            return std::nullopt;
        const char* begin = text_.data() + pos_;
        auto [end, error] = std::from_chars(begin, begin + 4, value, 16);
        if (error != std::errc() || end != begin + 4)
            return std::nullopt;
        pos_ += 4;
        return value;
    }

    static void appendUtf8(std::string& out, uint32_t c) {
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        } else {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 0x3F));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
    }

    std::optional<std::string> parseString() {
        if (!take('"'))
            return std::nullopt;
        std::string out;
        while (pos_ < text_.size()) {
            char c = text_[pos_++];
            if (c == '"')
                return out;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= text_.size())
                return std::nullopt;
            switch (text_[pos_++]) {
            case '"':
                out += '"';
                break;
            case '\\':
                out += '\\';
                break;
            case '/':
                out += '/';
                break;
            case 'b':
                out += '\b';
                break;
            case 'f':
                out += '\f';
                break;
            case 'n':
                out += '\n';
                break;
            case 'r':
                out += '\r';
                break;
            case 't':
                out += '\t';
                break;
            case 'u': {
                auto unit = parseHex4();
                if (!unit)
                    return std::nullopt;
                uint32_t code = *unit;
                if (code >= 0xD800 && code < 0xDC00 && takeWord("\\u")) {
                    auto low = parseHex4();
                    if (!low)
                        return std::nullopt;
                    code = 0x10000 + ((code - 0xD800) << 10) + ((*low - 0xDC00) & 0x3FF);
                }
                appendUtf8(out, code);
                break;
            }
            default:
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    std::optional<Json> parseArray(int depth) {
        take('[');
        Json::Array items;
        if (take(']'))
            return Json(std::move(items));
        do {
            auto item = parseValue(depth + 1);
            if (!item)
                return std::nullopt;
            items.push_back(std::move(*item));
        } while (take(','));
        return take(']') ? std::optional<Json>(std::move(items)) : std::nullopt;
    }

    std::optional<Json> parseObject(int depth) {
        take('{');
        Json::Object members;
        if (take('}'))
            return Json(std::move(members));
        do {
            auto key = parseString();
            if (!key || !take(':'))
                return std::nullopt;
            auto value = parseValue(depth + 1);
            if (!value)
                return std::nullopt;
            members[std::move(*key)] = std::move(*value);
        } while (take(','));
        return take('}') ? std::optional<Json>(std::move(members)) : std::nullopt;
    }

    std::string_view text_;
    size_t pos_ = 0;
};

void writeString(std::string& out, const std::string& text) {
    out += '"';
    for (char c : text) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
                out += buffer;
            } else {
                out += c;
            }
        }
    }
    out += '"';
}

} // namespace

std::optional<Json> Json::parse(std::string_view text) {
    return Parser(text).document();
}

const Json& Json::operator[](const std::string& key) const {
    static const Json null;
    const auto* object = std::get_if<Object>(&value_);
    if (!object)
        return null;
    auto it = object->find(key);
    return it == object->end() ? null : it->second;
}

const std::string& Json::str() const {
    static const std::string empty;
    const auto* text = std::get_if<std::string>(&value_);
    return text ? *text : empty;
}

double Json::number() const {
    const auto* value = std::get_if<double>(&value_);
    return value ? *value : 0;
}

const Json::Array& Json::array() const {
    static const Array empty;
    const auto* items = std::get_if<Array>(&value_);
    return items ? *items : empty;
}

const Json& Json::at(size_t index) const {
    static const Json null;
    return index < array().size() ? array()[index] : null;
}

std::string Json::dump() const {
    std::string out;
    write(out);
    return out;
}

void Json::write(std::string& out) const {
    if (isNull()) {
        out += "null";
    } else if (const auto* flag = std::get_if<bool>(&value_)) {
        out += *flag ? "true" : "false";
    } else if (const auto* value = std::get_if<double>(&value_)) {
        char buffer[32];
        bool whole = std::floor(*value) == *value && std::fabs(*value) < 1e15;
        std::snprintf(buffer, sizeof buffer, whole ? "%.0f" : "%.17g", *value);
        out += buffer;
    } else if (const auto* text = std::get_if<std::string>(&value_)) {
        writeString(out, *text);
    } else if (const auto* items = std::get_if<Array>(&value_)) {
        out += '[';
        for (size_t i = 0; i < items->size(); ++i) {
            if (i > 0)
                out += ',';
            (*items)[i].write(out);
        }
        out += ']';
    } else if (const auto* members = std::get_if<Object>(&value_)) {
        out += '{';
        bool first = true;
        for (const auto& [key, member] : *members) {
            if (!first)
                out += ',';
            first = false;
            writeString(out, key);
            out += ':';
            member.write(out);
        }
        out += '}';
    }
}

} // namespace anvil::tool
