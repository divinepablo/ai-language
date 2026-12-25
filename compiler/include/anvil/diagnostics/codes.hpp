#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace anvil {

/// Stable identity of an error, printed as `error[E0300]`. The numbers are a
/// public interface (people search for them, `anvilc explain` takes them), so
/// a code is never renumbered or reused once released. Ranges per category are
/// documented in DIAGNOSTICS.md; the entries live in codes.def.
enum class DiagCode : uint16_t {
#define ANVIL_DIAG(name, number, title, explanation, wrong, right) name = number,
#include "anvil/diagnostics/codes.def"
#undef ANVIL_DIAG
};

/// Everything `anvilc explain` knows about one code.
struct DiagInfo {
    DiagCode code;
    std::string_view title;
    std::string_view explanation;
    std::string_view wrong; // a complete program that triggers the code, or empty
    std::string_view right; // the same program, fixed, or empty
};

/// "E0300".
std::string codeName(DiagCode code);

/// Every registered code, in ascending order.
std::span<const DiagInfo> allDiagInfos();

const DiagInfo& diagInfo(DiagCode code);

/// Looks up a code as a user would type it ("E0300", "e0300"). Null if unknown.
const DiagInfo* findDiagInfo(std::string_view name);

/// The full `anvilc explain <CODE>` text.
std::string explainText(const DiagInfo& info);

} // namespace anvil
