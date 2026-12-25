#include "anvil/diagnostics/codes.hpp"

#include <cassert>
#include <cstdio>
#include <iterator>

namespace anvil {

namespace {

constexpr DiagInfo kInfos[] = {
#define ANVIL_DIAG(name, number, title, explanation, wrong, right)                                 \
    DiagInfo{DiagCode::name, title, explanation, wrong, right},
#include "anvil/diagnostics/codes.def"
#undef ANVIL_DIAG
};

constexpr bool ascending() {
    for (size_t i = 1; i < std::size(kInfos); ++i)
        if (kInfos[i - 1].code >= kInfos[i].code)
            return false;
    return true;
}
static_assert(ascending(), "codes.def must list codes in ascending order, without duplicates");

/// Raw strings in codes.def start and end with a newline for readability.
std::string_view trimNewlines(std::string_view text) {
    while (!text.empty() && text.front() == '\n')
        text.remove_prefix(1);
    while (!text.empty() && text.back() == '\n')
        text.remove_suffix(1);
    return text;
}

void appendIndented(std::string& out, std::string_view text) {
    text = trimNewlines(text);
    while (true) {
        size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        if (!line.empty())
            out += "    ";
        out += line;
        out += '\n';
        if (end == std::string_view::npos)
            return;
        text.remove_prefix(end + 1);
    }
}

} // namespace

std::string codeName(DiagCode code) {
    char buffer[8];
    std::snprintf(buffer, sizeof buffer, "E%04u", static_cast<unsigned>(code));
    return buffer;
}

std::span<const DiagInfo> allDiagInfos() {
    return kInfos;
}

const DiagInfo& diagInfo(DiagCode code) {
    for (const DiagInfo& info : kInfos)
        if (info.code == code)
            return info;
    assert(false && "unregistered diagnostic code");
    return kInfos[0];
}

const DiagInfo* findDiagInfo(std::string_view name) {
    std::string wanted(name);
    if (!wanted.empty() && wanted[0] == 'e')
        wanted[0] = 'E';
    for (const DiagInfo& info : kInfos)
        if (codeName(info.code) == wanted)
            return &info;
    return nullptr;
}

std::string explainText(const DiagInfo& info) {
    std::string out = codeName(info.code) + ": ";
    out += info.title;
    out += "\n\n";
    out += trimNewlines(info.explanation);
    out += '\n';
    if (!info.wrong.empty()) {
        out += "\nWrong:\n\n";
        appendIndented(out, info.wrong);
    }
    if (!info.right.empty()) {
        out += "\nRight:\n\n";
        appendIndented(out, info.right);
    }
    return out;
}

} // namespace anvil
