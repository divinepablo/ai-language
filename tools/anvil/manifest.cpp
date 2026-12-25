#include "manifest.hpp"

#include <fstream>
#include <set>
#include <sstream>
#include <string_view>

namespace anvil::tool {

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

bool collectDependencies(const Manifest& manifest, std::set<std::filesystem::path>& seen,
                         std::vector<std::filesystem::path>& out, std::string& error) {
    for (const Dependency& dep : manifest.dependencies) {
        auto path = dep.spec.find("path");
        std::error_code ec;
        std::filesystem::path root =
            std::filesystem::weakly_canonical(manifest.root / path->second, ec);
        if (!seen.insert(root).second)
            continue;
        std::filesystem::path file = root / "anvil.toml";
        if (!std::filesystem::exists(file, ec)) {
            error = (manifest.root / "anvil.toml").string() + ":" + std::to_string(dep.line) +
                    ": dependency '" + dep.name + "' has no anvil.toml in " + root.string();
            return false;
        }
        auto loaded = loadManifest(file, error);
        if (!loaded)
            return false;
        out.push_back(loaded->sourceDir());
        if (!collectDependencies(*loaded, seen, out, error))
            return false;
    }
    return true;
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
        if (dep.spec.size() != 1 || !dep.spec.count("path"))
            return fail("dependency '" + key + "' needs exactly one key, 'path'");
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
                    std::string& error) {
    std::error_code ec;
    std::set<std::filesystem::path> seen{std::filesystem::weakly_canonical(manifest.root, ec)};
    return collectDependencies(manifest, seen, out, error);
}

} // namespace anvil::tool
