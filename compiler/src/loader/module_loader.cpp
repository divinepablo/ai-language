#include "anvil/loader/module_loader.hpp"

#include "anvil/parser/parser.hpp"
#include "anvil/platform/platform.hpp"

#include <cstdlib>
#include <system_error>

namespace anvil {

namespace fs = std::filesystem;

namespace {

std::vector<fs::path> stdlibCandidates() {
    fs::path exe = platform::executablePath();
    if (exe.empty())
        return {};
    // Build layout (build/compiler/anvilc -> repo/stdlib), then a conventional
    // installed layout (anvilc next to stdlib/).
    return {exe.parent_path() / ".." / ".." / "stdlib", exe.parent_path() / "stdlib"};
}

} // namespace

std::string joinModulePath(const std::vector<std::string>& parts) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0)
            out += ".";
        out += parts[i];
    }
    return out;
}

std::optional<fs::path> findStdlib() {
    std::error_code ec;
    for (const fs::path& dir : stdlibCandidates())
        if (fs::is_directory(dir / "std", ec))
            return dir.lexically_normal();
    return std::nullopt;
}

ModuleLoader::ModuleLoader(SourceManager& sources, DiagnosticEngine& diags, Options options)
    : sources_(sources), diags_(diags), options_(std::move(options)),
      stdlibDirs_(stdlibCandidates()) {
    if (const char* env = std::getenv("ANVIL_PATH")) {
        std::string paths = env;
        size_t start = 0;
        while (start <= paths.size()) {
            size_t end = paths.find(';', start);
            if (end == std::string::npos)
                end = paths.size();
            if (end > start)
                envDirs_.emplace_back(paths.substr(start, end - start));
            start = end + 1;
        }
    }
}

bool ModuleLoader::load(const std::string& rootPath, std::vector<ast::SourceFile>& out) {
    auto rootUnit = parseFile(rootPath);
    if (!rootUnit)
        return false;
    rootDir_ = fs::path(rootPath).parent_path();
    std::string rootName = joinModulePath(rootUnit->moduleName);
    if (!rootName.empty())
        state_[rootName] = State::Loaded;
    out.push_back(std::move(*rootUnit));
    // Breadth of the import graph, depth-first for cycle detection.
    if (!loadImports(out[0], rootDir_, out))
        return false;
    for (const std::string& name : options_.implicitModules) {
        std::vector<std::string> parts;
        for (size_t start = 0, dot = 0; dot != std::string::npos; start = dot + 1) {
            dot = name.find('.', start);
            parts.push_back(name.substr(start, dot - start));
        }
        if (!loadModule(parts, {}, rootDir_, out))
            return false;
    }
    return !diags_.hadError();
}

std::vector<fs::path> ModuleLoader::searchDirs(const fs::path& unitDir) const {
    std::vector<fs::path> dirs{unitDir, rootDir_};
    dirs.insert(dirs.end(), options_.extraDirs.begin(), options_.extraDirs.end());
    dirs.insert(dirs.end(), envDirs_.begin(), envDirs_.end());
    dirs.insert(dirs.end(), stdlibDirs_.begin(), stdlibDirs_.end());
    return dirs;
}

std::optional<ast::SourceFile> ModuleLoader::parseFile(const fs::path& path) {
    std::optional<FileID> fileId;
    if (options_.overlay)
        if (auto contents = options_.overlay(path))
            fileId = sources_.addFile(path.string(), std::move(*contents));
    if (!fileId)
        fileId = sources_.addFileFromDisk(path.string());
    if (!fileId) {
        diags_.error(DiagCode::CannotOpenFile, {}, "cannot open '" + path.string() + "'");
        return std::nullopt;
    }
    fileIds_.push_back(*fileId);
    Parser parser(sources_, *fileId, diags_);
    return parser.parseFile();
}

bool ModuleLoader::loadImports(const ast::SourceFile& unit, const fs::path& unitDir,
                               std::vector<ast::SourceFile>& out) {
    for (const ast::UseDecl& use : unit.uses)
        if (!loadModule(use.path, use.span, unitDir, out))
            return false;
    return true;
}

bool ModuleLoader::loadModule(const std::vector<std::string>& modulePath, Span span,
                              const fs::path& unitDir, std::vector<ast::SourceFile>& out) {
    std::string name = joinModulePath(modulePath);
    auto it = state_.find(name);
    if (it != state_.end()) {
        if (it->second == State::Loading)
            diags_.error(DiagCode::CyclicImport, span, "cyclic import of module '" + name + "'");
        return true;
    }

    fs::path relative;
    for (const std::string& part : modulePath)
        relative /= part;
    relative += ".anv";

    fs::path found;
    for (const fs::path& dir : searchDirs(unitDir)) {
        std::error_code ec;
        fs::path candidate = dir / relative;
        if (fs::exists(candidate, ec)) {
            found = candidate;
            break;
        }
    }
    if (found.empty()) {
        diags_.error(DiagCode::ModuleNotFound, span,
                     "cannot find module '" + name + "' (looked for " +
                         relative.generic_string() +
                         " next to the importing file, in ANVIL_PATH, and "
                         "in the stdlib)");
        return true;
    }

    state_[name] = State::Loading;
    auto imported = parseFile(found);
    if (!imported)
        return true;
    if (joinModulePath(imported->moduleName) != name) {
        diags_.error(DiagCode::ModuleNameMismatch, span,
                     "file '" + found.generic_string() + "' declares module '" +
                         joinModulePath(imported->moduleName) + "', expected '" + name + "'");
    }
    out.push_back(std::move(*imported));
    // Recurse on the just-added file (index stays valid: we only append).
    if (!loadImports(out[out.size() - 1], found.parent_path(), out))
        return false;
    state_[name] = State::Loaded;
    return true;
}

} // namespace anvil
