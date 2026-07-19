#include "anvil/diagnostics/source_manager.hpp"

#include <algorithm>
#include <cassert>
#include <fstream>
#include <sstream>

namespace anvil {

FileID SourceManager::addFile(std::string name, std::string contents) {
    files_.push_back(File{std::move(name), std::move(contents), {}});
    return FileID{static_cast<uint32_t>(files_.size())};
}

std::optional<FileID> SourceManager::addFileFromDisk(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::nullopt;
    std::ostringstream buffer;
    buffer << in.rdbuf();
    if (in.bad())
        return std::nullopt;
    std::string contents = std::move(buffer).str();
    if (contents.size() >= 3 && contents[0] == '\xEF' && contents[1] == '\xBB' &&
        contents[2] == '\xBF')
        contents.erase(0, 3);
    return addFile(path, std::move(contents));
}

const SourceManager::File& SourceManager::get(FileID id) const {
    assert(id.isValid() && id.value <= files_.size() && "invalid FileID");
    return files_[id.value - 1];
}

std::string_view SourceManager::fileName(FileID id) const { return get(id).name; }

std::string_view SourceManager::contents(FileID id) const { return get(id).contents; }

std::string_view SourceManager::text(Span span) const {
    std::string_view all = contents(span.file);
    assert(span.begin <= span.end && span.end <= all.size() && "span out of range");
    return all.substr(span.begin, span.length());
}

void SourceManager::ensureLineOffsets(const File& file) {
    if (!file.lineOffsets.empty())
        return;
    file.lineOffsets.push_back(0);
    for (uint32_t i = 0; i < file.contents.size(); ++i) {
        if (file.contents[i] == '\n')
            file.lineOffsets.push_back(i + 1);
    }
}

LineCol SourceManager::lineCol(FileID id, uint32_t offset) const {
    const File& file = get(id);
    assert(offset <= file.contents.size() && "offset out of range");
    ensureLineOffsets(file);
    const auto& starts = file.lineOffsets;
    auto it = std::upper_bound(starts.begin(), starts.end(), offset);
    auto lineIndex = static_cast<uint32_t>(it - starts.begin()) - 1;
    return LineCol{lineIndex + 1, offset - starts[lineIndex] + 1};
}

std::string_view SourceManager::lineText(FileID id, uint32_t line) const {
    const File& file = get(id);
    ensureLineOffsets(file);
    const auto& starts = file.lineOffsets;
    assert(line >= 1 && line <= starts.size() && "line out of range");
    uint32_t begin = starts[line - 1];
    uint32_t end = (line < starts.size()) ? starts[line] - 1
                                          : static_cast<uint32_t>(file.contents.size());
    if (end > begin && file.contents[end - 1] == '\r')
        --end;
    return std::string_view(file.contents).substr(begin, end - begin);
}

} // namespace anvil
