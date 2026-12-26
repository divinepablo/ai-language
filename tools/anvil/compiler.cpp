#include "compiler.hpp"

#include "anvil/platform/platform.hpp"

#include <cstdlib>
#include <fstream>
#include <random>
#include <system_error>

namespace anvil::tool {

namespace fs = std::filesystem;

const char* const NoCompiler =
    "cannot find 'anvilc1'; it belongs next to this program or on PATH";

std::string findCompiler() {
    return platform::findTool("anvilc1", "ANVILC");
}

void useSearchPath(const std::vector<fs::path>& dirs) {
    static const std::string inherited = [] {
        const char* env = std::getenv("ANVIL_PATH");
        return std::string(env ? env : "");
    }();
    std::string joined;
    for (const fs::path& dir : dirs)
        joined += dir.string() + ";";
    platform::setEnvironment("ANVIL_PATH", joined + inherited);
}

std::optional<Json> ask(const std::string& kind, const fs::path& file, std::string& error,
                        const std::vector<Overlay>& overlays, std::optional<uint32_t> at) {
    std::string compiler = findCompiler();
    if (compiler.empty()) {
        error = NoCompiler;
        return std::nullopt;
    }
    std::vector<std::string> args{"query", kind, file.string()};
    if (at)
        args.push_back("--at=" + std::to_string(*at));
    for (const Overlay& overlay : overlays)
        args.insert(args.end(), {"--overlay", overlay.file.string(), overlay.contents.string()});
    auto result = platform::runProcess(compiler, args);
    if (result.launched && result.exitCode == 0)
        if (auto answer = Json::parse(result.output))
            return answer;
    error = "'" + compiler + "' did not answer about " + file.string() + " (exit code " +
            std::to_string(result.exitCode) + ")";
    if (size_t end = result.output.find('\n'); end != std::string::npos && result.output[0] != '{')
        error += ": " + result.output.substr(0, end);
    return std::nullopt;
}

TemporaryDir::TemporaryDir() {
    std::error_code ec;
    fs::path base = fs::temp_directory_path(ec);
    std::random_device random;
    for (int attempt = 0; attempt < 16 && path_.empty() && !ec; ++attempt) {
        fs::path dir = base / ("anvil-" + std::to_string(random()));
        if (fs::create_directory(dir, ec)) {
            path_ = dir;
            fs::permissions(dir, fs::perms::owner_all, ec); // what it will hold is private
        }
    }
}

fs::path TemporaryDir::write(const std::string& name, const std::string& text) const {
    if (path_.empty())
        return {};
    std::ofstream out(path_ / name, std::ios::binary);
    out << text;
    return out.flush() ? path_ / name : fs::path();
}

void TemporaryDir::remove() {
    std::error_code ec;
    if (!path_.empty())
        fs::remove_all(path_, ec);
    path_.clear();
}

std::string errorText(const Json& answer) {
    std::string out;
    for (const Json& diagnostic : answer["diagnostics"].array())
        out += diagnostic["text"].str();
    return out;
}

std::string errorTotal(size_t count) {
    if (count == 0)
        return {};
    return std::to_string(count) + (count == 1 ? " error generated.\n" : " errors generated.\n");
}

std::vector<Token> tokensOf(const Json& outline) {
    std::vector<Token> out;
    for (const Json& token : outline["tokens"].array())
        out.push_back({Range(token), token.at(2).str()});
    return out;
}

} // namespace anvil::tool
