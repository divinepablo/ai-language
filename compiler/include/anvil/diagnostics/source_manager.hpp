#pragma once

#include "anvil/diagnostics/span.hpp"

#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

/// 1-based line/column position. Columns count bytes within the line (no tab
/// expansion, no Unicode width logic).
struct LineCol {
    uint32_t line = 0;
    uint32_t col = 0;

    friend bool operator==(LineCol, LineCol) = default;
};

/// Owns the contents of every loaded source file and maps byte offsets to
/// human-readable positions. The only component that ever touches the filesystem
/// for source input.
class SourceManager {
public:
    /// Registers in-memory contents under the given display name.
    FileID addFile(std::string name, std::string contents);

    /// Loads a file from disk (read as binary; a UTF-8 BOM is stripped).
    /// Returns std::nullopt if the file cannot be read.
    std::optional<FileID> addFileFromDisk(const std::string& path);

    std::string_view fileName(FileID id) const;
    std::string_view contents(FileID id) const;

    /// The source text a span covers.
    std::string_view text(Span span) const;

    /// Line/column for a byte offset. `offset == contents(id).size()` (end of file)
    /// is valid and maps just past the last line's text.
    LineCol lineCol(FileID id, uint32_t offset) const;

    /// Text of a 1-based line, without its trailing newline (CRLF-safe).
    std::string_view lineText(FileID id, uint32_t line) const;

private:
    struct File {
        std::string name;
        std::string contents;
        // Lazily built table: byte offset of the start of each line.
        mutable std::vector<uint32_t> lineOffsets;
    };

    const File& get(FileID id) const;
    static void ensureLineOffsets(const File& file);

    std::deque<File> files_; // deque: contents stay in place as files are added
};

} // namespace anvil
