#pragma once

// anvil.toml: the project manifest. Only the subset of TOML the manifest needs is
// read: [sections], `key = "string"` and `key = { a = "x", b = "y" }`.

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace anvil::tool {

struct Dependency {
    std::string name;
    std::map<std::string, std::string> spec; // { path = "../other" }
    int line = 0;
};

struct Manifest {
    std::filesystem::path root; // directory holding anvil.toml
    std::string name;
    std::string version;
    std::string entry = "src/main.anv";
    std::vector<Dependency> dependencies;

    std::filesystem::path entryPath() const { return root / entry; }
    /// Where module paths start: 'use a.b' is <sourceDir>/a/b.anv.
    std::filesystem::path sourceDir() const { return entryPath().parent_path(); }
};

/// Parses manifest text. On failure returns nullopt and sets `error` to
/// "<line>: <message>".
std::optional<Manifest> parseManifest(const std::string& text, std::string& error);

/// Finds anvil.toml in `start` or the nearest parent directory.
std::optional<std::filesystem::path> findManifest(std::filesystem::path start);

/// Loads and validates the manifest, prefixing errors with the file's path.
std::optional<Manifest> loadManifest(const std::filesystem::path& file, std::string& error);

/// Puts a Git dependency into the directory `into`, which does not exist yet.
using Fetch = std::function<bool(const Dependency& dep, const std::filesystem::path& into,
                                 std::string& error)>;

/// Source directories of all dependencies, transitively, each once. Git dependencies live
/// in build/packages/ of `manifest`'s project; without `fetch`, one that is not there yet
/// is an error.
bool dependencyDirs(const Manifest& manifest, std::vector<std::filesystem::path>& out,
                    std::string& error, const Fetch& fetch = nullptr);

} // namespace anvil::tool
