#include "manifest.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string_view>

namespace anvil::tool {

namespace fs = std::filesystem;

namespace {

/// A cursor over one line of the manifest.
class LineReader {
  public:
    explicit LineReader(std::string_view text) : text_(text) {}

    void skipSpace() {
        while (pos_ < text_.size() && (text_[pos_] == ' ' || text_[pos_] == '\t'))
            ++pos_;
    }
    bool atEnd() {
        skipSpace();
        return pos_ >= text_.size() || text_[pos_] == '#';
    }
    bool take(char c) {
        skipSpace();
        if (pos_ >= text_.size() || text_[pos_] != c)
            return false;
        ++pos_;
        return true;
    }
    std::string key() {
        skipSpace();
        size_t begin = pos_;
        while (pos_ < text_.size() && (std::isalnum(static_cast<unsigned char>(text_[pos_])) ||
                                       text_[pos_] == '_' || text_[pos_] == '-'))
            ++pos_;
        return std::string(text_.substr(begin, pos_ - begin));
    }
    /// A basic "..." string with \" and \\ escapes, or a literal '...' string.
    std::optional<std::string> string() {
        skipSpace();
        if (pos_ >= text_.size() || (text_[pos_] != '"' && text_[pos_] != '\''))
            return std::nullopt;
        char quote = text_[pos_++];
        std::string out;
        while (pos_ < text_.size() && text_[pos_] != quote) {
            if (quote == '"' && text_[pos_] == '\\') {
                ++pos_;
                if (pos_ >= text_.size() || (text_[pos_] != '"' && text_[pos_] != '\\'))
                    return std::nullopt;
            }
            out += text_[pos_++];
        }
        if (pos_ >= text_.size())
            return std::nullopt;
        ++pos_;
        return out;
    }

  private:
    std::string_view text_;
    size_t pos_ = 0;
};

bool isPackageName(const std::string& name) {
    if (name.empty() || (!std::isalpha(static_cast<unsigned char>(name[0])) && name[0] != '_'))
        return false;
    for (char c : name)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-')
            return false;
    return true;
}

/// Walks the dependencies of the project in `project` and of everything it needs.
class DependencyWalk {
  public:
    DependencyWalk(const Manifest& project, std::vector<fs::path>& out, std::string& error,
                   const Fetch& fetch)
        : packages_(project.root / "build" / "packages"), out_(out), error_(error), fetch_(fetch) {
        std::error_code ec;
        seen_.insert(fs::weakly_canonical(project.root, ec));
    }

    bool visit(const Manifest& manifest) {
        for (const Dependency& dep : manifest.dependencies) {
            auto fail = [&](const std::string& message) {
                error_ = (manifest.root / "anvil.toml").string() + ":" + std::to_string(dep.line) +
                         ": dependency '" + dep.name + "' " + message;
                return false;
            };
            std::error_code ec;
            fs::path root;
            if (auto path = dep.spec.find("path"); path != dep.spec.end()) {
                root = manifest.root / path->second;
            } else {
                // One version of each package: modules have no version in their names.
                const std::string& rev = dep.spec.at("rev");
                auto [chosen, first] = revisions_.emplace(dep.name, rev);
                if (!first && chosen->second != rev)
                    return fail("is needed at '" + rev + "' here and at '" + chosen->second +
                                "' elsewhere; change one of them");
                std::string directory = dep.name + "-" + rev;
                std::replace(directory.begin(), directory.end(), '/', '_');
                root = packages_ / directory;
                if (!fs::exists(root, ec)) {
                    if (!fetch_)
                        return fail("has not been fetched; run 'anvil check'");
                    std::string problem;
                    if (!fetch_(dep, root, problem))
                        return fail(problem);
                }
            }
            root = fs::weakly_canonical(root, ec);
            if (!seen_.insert(root).second)
                continue;
            if (!fs::exists(root / "anvil.toml", ec))
                return fail("has no anvil.toml in " + root.string());
            auto loaded = loadManifest(root / "anvil.toml", error_);
            if (!loaded)
                return false;
            out_.push_back(loaded->sourceDir());
            if (!visit(*loaded))
                return false;
        }
        return true;
    }

  private:
    fs::path packages_;
    std::vector<fs::path>& out_;
    std::string& error_;
    const Fetch& fetch_;
    std::set<fs::path> seen_;
    std::map<std::string, std::string> revisions_; // of Git dependencies, by name
};

/// A tag or commit name that is safe in a path and on git's command line.
bool isRevision(const std::string& rev) {
    if (rev.empty() || rev[0] == '-' || rev[0] == '.' || rev.find("..") != std::string::npos)
        return false;
    return std::all_of(rev.begin(), rev.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == '/' || c == '+';
    });
}

} // namespace

std::optional<Manifest> parseManifest(const std::string& text, std::string& error) {
    Manifest manifest;
    std::istringstream in(text);
    std::string line, section;
    int number = 0;
    auto fail = [&](const std::string& message) {
        error = std::to_string(number) + ": " + message;
        return std::nullopt;
    };

    while (std::getline(in, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        LineReader reader(line);
        if (reader.atEnd())
            continue;
        if (reader.take('[')) {
            section = reader.key();
            if (!reader.take(']') || !reader.atEnd())
                return fail("expected a section such as [package]");
            if (section != "package" && section != "dependencies")
                return fail("unknown section [" + section +
                            "]; expected [package] or [dependencies]");
            continue;
        }

        std::string key = reader.key();
        if (key.empty() || !reader.take('='))
            return fail("expected 'key = value'");
        if (section.empty())
            return fail("'" + key + "' must come after a section such as [package]");

        if (section == "package") {
            auto value = reader.string();
            if (!value || !reader.atEnd())
                return fail("'" + key + "' must be a quoted string");
            if (key == "name")
                manifest.name = *value;
            else if (key == "version")
                manifest.version = *value;
            else if (key == "entry")
                manifest.entry = *value;
            else
                return fail("unknown key '" + key + "' in [package]");
            continue;
        }

        Dependency dep{key, {}, number};
        if (!reader.take('{'))
            return fail("write a dependency as '" + key + " = { path = \"../" + key + "\" }'");
        while (!reader.take('}')) {
            std::string field = reader.key();
            if (field.empty() || !reader.take('='))
                return fail("expected 'key = \"value\"' inside '{ }'");
            auto value = reader.string();
            if (!value)
                return fail("'" + field + "' must be a quoted string");
            dep.spec[field] = *value;
            if (!reader.take(',')) {
                if (!reader.take('}'))
                    return fail("expected ',' or '}'");
                break;
            }
        }
        if (!reader.atEnd())
            return fail("unexpected text after '}'");
        bool isPath = dep.spec.size() == 1 && dep.spec.count("path");
        bool isGit = dep.spec.size() == 2 && dep.spec.count("git") && dep.spec.count("rev");
        if (!isPath && !isGit)
            return fail("dependency '" + key + "' needs either 'path', or 'git' and 'rev'");
        if (!isPackageName(key))
            return fail("'" + key + "' is not a package name");
        if (isGit && (dep.spec["git"].empty() || dep.spec["git"][0] == '-'))
            return fail("'git' must be the address of a repository");
        if (isGit && !isRevision(dep.spec["rev"]))
            return fail("'rev' must be a tag or a commit, not '" + dep.spec["rev"] + "'");
        manifest.dependencies.push_back(std::move(dep));
    }

    number = 1;
    if (!isPackageName(manifest.name))
        return fail(manifest.name.empty() ? "[package] needs a 'name'"
                                          : "package name '" + manifest.name +
                                                "' may only use letters, digits, '_' and '-'");
    return manifest;
}

std::optional<std::filesystem::path> findManifest(std::filesystem::path start) {
    std::error_code ec;
    start = std::filesystem::absolute(start, ec);
    while (true) {
        std::filesystem::path candidate = start / "anvil.toml";
        if (std::filesystem::exists(candidate, ec))
            return candidate;
        std::filesystem::path parent = start.parent_path();
        if (parent == start)
            return std::nullopt;
        start = parent;
    }
}

std::optional<Manifest> loadManifest(const std::filesystem::path& file, std::string& error) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    if (!in) {
        error = "cannot read " + file.string();
        return std::nullopt;
    }
    std::string problem;
    auto manifest = parseManifest(text.str(), problem);
    if (!manifest) {
        error = file.string() + ":" + problem;
        return std::nullopt;
    }
    manifest->root = file.parent_path();
    return manifest;
}

bool dependencyDirs(const Manifest& manifest, std::vector<std::filesystem::path>& out,
                    std::string& error, const Fetch& fetch) {
    return DependencyWalk(manifest, out, error, fetch).visit(manifest);
}

} // namespace anvil::tool
