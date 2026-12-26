#pragma once

// The files open in the editor, and asking the compiler about them as they are there. It
// reads unsaved text from a directory that belongs to this process.

#include "compiler.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>

namespace anvil::lsp {

class Buffers {
  public:
    void set(const std::filesystem::path& file, std::string text);
    void close(const std::filesystem::path& file);

    /// What is in `file`: its unsaved text, or else what is on disk.
    std::string read(const std::filesystem::path& file) const;

    /// tool::ask about `file` as if it had `text` in it. Finds modules the way `anvil`
    /// does in the project that the file belongs to.
    std::optional<tool::Json> ask(const std::string& kind, const std::filesystem::path& file,
                                  const std::string& text, std::string& error,
                                  std::optional<uint32_t> at = std::nullopt) const;

    /// Deletes the directory.
    void cleanUp() { dir_.remove(); }

    /// The same for every way to write the path of one file.
    static std::string keyOf(const std::filesystem::path& file);

  private:
    struct Buffer {
        std::filesystem::path file;
        std::string text;
        std::filesystem::path copy; // where the compiler can read it
    };

    std::unordered_map<std::string, Buffer> open_;
    tool::TemporaryDir dir_;
    int copies_ = 0;
};

} // namespace anvil::lsp
