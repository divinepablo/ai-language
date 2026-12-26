#include "buffers.hpp"

#include "manifest.hpp"

#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>
#include <vector>

namespace anvil::lsp {

namespace fs = std::filesystem;

namespace {

/// Directories the project adds to the module search, so the editor resolves imports
/// exactly as `anvil build` does.
std::vector<fs::path> projectDirs(const fs::path& file) {
    std::vector<fs::path> dirs;
    std::string ignored; // a broken manifest is reported by `anvil`, not here
    if (auto manifestPath = tool::findManifest(file.parent_path()))
        if (auto manifest = tool::loadManifest(*manifestPath, ignored)) {
            dirs.push_back(manifest->sourceDir());
            tool::dependencyDirs(*manifest, dirs, ignored);
        }
    return dirs;
}

std::optional<std::string> onDisk(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(in), {});
}

} // namespace

std::string Buffers::keyOf(const fs::path& file) {
    std::error_code ec;
    fs::path canonical = fs::weakly_canonical(file, ec);
    return (ec ? file : canonical).generic_string();
}

void Buffers::set(const fs::path& file, std::string text) {
    Buffer& buffer = open_[keyOf(file)];
    buffer.file = file;
    buffer.text = std::move(text);
    std::string name = buffer.copy.empty() ? std::to_string(copies_++) + ".anv"
                                           : buffer.copy.filename().string();
    buffer.copy = dir_.write(name, buffer.text);
}

void Buffers::close(const fs::path& file) {
    auto it = open_.find(keyOf(file));
    if (it == open_.end())
        return;
    std::error_code ec;
    fs::remove(it->second.copy, ec);
    open_.erase(it);
}

std::string Buffers::read(const fs::path& file) const {
    auto it = open_.find(keyOf(file));
    return it != open_.end() ? it->second.text : onDisk(file).value_or("");
}

std::optional<tool::Json> Buffers::ask(const std::string& kind, const fs::path& file,
                                       const std::string& text, std::string& error,
                                       std::optional<uint32_t> at) const {
    fs::path contents = dir_.write("asked.anv", text);
    if (contents.empty()) {
        error = "cannot write temporary files";
        return std::nullopt;
    }
    std::string key = keyOf(file);
    std::vector<tool::Overlay> overlays;
    for (const auto& [other, buffer] : open_)
        // Leaving out what is saved keeps the command line short.
        if (other != key && onDisk(buffer.file) != buffer.text)
            overlays.push_back({buffer.file, buffer.copy});
    overlays.push_back({file, contents});
    tool::useSearchPath(projectDirs(file));
    return tool::ask(kind, file, error, overlays, at);
}

} // namespace anvil::lsp
