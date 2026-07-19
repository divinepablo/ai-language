#pragma once

#include <algorithm>
#include <cstdint>

namespace anvil {

/// Identifies a file registered with a SourceManager. Value 0 is invalid.
struct FileID {
    uint32_t value = 0;

    bool isValid() const { return value != 0; }
    friend bool operator==(FileID, FileID) = default;
};

/// Half-open byte range [begin, end) within one source file. Every token, AST node,
/// and diagnostic carries one (ARCHITECTURE.md invariant 2). Offsets are bytes, not
/// characters; line/column conversion lives in SourceManager.
struct Span {
    FileID file;
    uint32_t begin = 0;
    uint32_t end = 0;

    uint32_t length() const { return end - begin; }
    bool isValid() const { return file.isValid(); }

    /// Smallest span covering both inputs (must be in the same file).
    static Span merge(Span a, Span b) {
        return {a.file, std::min(a.begin, b.begin), std::max(a.end, b.end)};
    }

    friend bool operator==(const Span&, const Span&) = default;
};

} // namespace anvil
