#pragma once

// Turns a root file into the parsed files of a whole program by following its `use`
// declarations (D-0018). Shared by the compiler and every tool, so they all agree on
// which file a module name means.

#include "anvil/ast/ast.hpp"
#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace anvil {

/// {"std", "io"} -> "std.io".
std::string joinModulePath(const std::vector<std::string>& parts);

/// The standard library's directory next to the running executable, if there is one.
std::optional<std::filesystem::path> findStdlib();

/// Loads the root file plus every transitively `use`d module. `use a.b` maps to
/// a/b.anv, searched in the importing file's directory, the root file's directory,
/// `extraDirs`, each ANVIL_PATH entry, then the stdlib next to the compiler.
class ModuleLoader {
  public:
    struct Options {
        std::vector<std::filesystem::path> extraDirs;
        /// Modules the program needs although no `use` names them.
        std::vector<std::string> implicitModules;
        /// Contents to use instead of what is on disk, such as unsaved editor buffers.
        std::function<std::optional<std::string>(const std::filesystem::path&)> overlay;
    };

    ModuleLoader(SourceManager& sources, DiagnosticEngine& diags)
        : ModuleLoader(sources, diags, Options{}) {}
    ModuleLoader(SourceManager& sources, DiagnosticEngine& diags, Options options);

    /// Appends the parsed files, root first. Returns false if anything went wrong; `out`
    /// then still holds every file that could be read.
    bool load(const std::string& rootPath, std::vector<ast::SourceFile>& out);

    /// The source of each file `load` appended, in the same order.
    const std::vector<FileID>& fileIds() const { return fileIds_; }

    /// Where an import is looked for, in order, for a file in `unitDir`.
    std::vector<std::filesystem::path> searchDirs(const std::filesystem::path& unitDir) const;

  private:
    enum class State { Loading, Loaded };

    std::optional<ast::SourceFile> parseFile(const std::filesystem::path& path);
    bool loadModule(const std::vector<std::string>& modulePath, Span span,
                    const std::filesystem::path& unitDir, std::vector<ast::SourceFile>& out);
    bool loadImports(const ast::SourceFile& unit, const std::filesystem::path& unitDir,
                     std::vector<ast::SourceFile>& out);

    SourceManager& sources_;
    DiagnosticEngine& diags_;
    Options options_;
    std::filesystem::path rootDir_;
    std::vector<std::filesystem::path> envDirs_;
    std::vector<std::filesystem::path> stdlibDirs_;
    std::unordered_map<std::string, State> state_;
    std::vector<FileID> fileIds_;
};

} // namespace anvil
