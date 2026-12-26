#include "analysis.hpp"

#include "keywords.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <system_error>
#include <utility>

namespace anvil::lsp {

namespace fs = std::filesystem;
using tool::Json;
using tool::Range;

namespace {

bool isWordChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

std::string trimmed(std::string_view text) {
    size_t begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string_view::npos)
        return {};
    return std::string(text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1));
}

Declaration::Kind declarationKind(const std::string& kind) {
    return kind == "function"   ? Declaration::Function
           : kind == "struct"   ? Declaration::Struct
           : kind == "choice"   ? Declaration::Choice
           : kind == "constant" ? Declaration::Constant
           : kind == "field"    ? Declaration::Field
           : kind == "case"     ? Declaration::Case
                                : Declaration::Variable;
}

Completion::Kind completionKind(const std::string& kind) {
    return kind == "function"   ? Completion::Function
           : kind == "constant" ? Completion::Constant
           : kind == "type"     ? Completion::Struct
           : kind == "module"   ? Completion::Module
           : kind == "field"    ? Completion::Field
           : kind == "case"     ? Completion::EnumMember
                                : Completion::Variable;
}

} // namespace

// ---------------------------------------------------------------------------
// Analysis
// ---------------------------------------------------------------------------

Analysis::Analysis(const fs::path& file, const std::string& text, const Buffers& buffers) {
    files_.push_back({sources_.addFile(file.string(), text), ""});
    auto answer = buffers.ask("index", file, text, failure_);
    if (!answer)
        return;

    const Json::Array& files = (*answer)["files"].array();
    for (size_t i = 1; i < files.size(); ++i) {
        const std::string& path = files[i]["path"].str();
        files_.push_back({sources_.addFile(path, buffers.read(path)), files[i]["module"].str()});
    }
    for (const Json& use : (*answer)["files"].at(0)["uses"].array())
        uses_.push_back({use["module"].str(), inRoot(use["span"])});

    for (const Json& d : (*answer)["diagnostics"].array()) {
        Diagnostic out{spanOf(d["span"]), d["message"].str(), d["code"].str(), {}, {}};
        for (const Json& help : d["help"].array())
            out.helps.push_back(help.str());
        for (const Json& note : d["notes"].array())
            out.notes.push_back({spanOf(note["span"]), note["message"].str()});
        diagnostics_.push_back(std::move(out));
    }

    declarations_ = declarationsIn((*answer)["declarations"]);
    const Json& entities = (*answer)["entities"];
    for (const Json& occurrence : (*answer)["occurrences"].array()) {
        const Json& entity = entities.at(size_t(occurrence.at(2).number()));
        occurrences_.push_back({inRoot(occurrence), spanOf(entity["definition"]),
                                entity["text"].str(), entity["doc"].str()});
    }
    std::stable_sort(
        occurrences_.begin(), occurrences_.end(),
        [](const Occurrence& x, const Occurrence& y) { return x.span.begin < y.span.begin; });
    for (const Json& keyword : (*answer)["keywords"].array())
        keywords_.push_back(inRoot(keyword));
}

/// Another program may have changed the file since the compiler read it.
Span Analysis::clamped(FileID file, Range range) const {
    uint32_t size = uint32_t(sources_.contents(file).size());
    uint32_t begin = std::min(range.begin, size);
    return {file, begin, std::clamp(range.end, begin, size)};
}

Span Analysis::inRoot(const Json& range) const {
    return clamped(files_[0].id, Range(range));
}

Span Analysis::spanOf(const Json& place) const {
    size_t file = size_t(place.at(0).number());
    if (place.isNull() || file >= files_.size())
        return {};
    Range range;
    range.begin = uint32_t(place.at(1).number());
    range.end = uint32_t(place.at(2).number());
    return clamped(files_[file].id, range);
}

std::vector<Declaration> Analysis::declarationsIn(const Json& list) const {
    std::vector<Declaration> out;
    for (const Json& d : list.array())
        out.push_back({d["name"].str(), declarationKind(d["kind"].str()), inRoot(d["span"]),
                       inRoot(d["nameSpan"]), declarationsIn(d["members"])});
    return out;
}

Span Analysis::importOf(FileID file) const {
    size_t index = 0;
    while (index < files_.size() && files_[index].id != file)
        ++index;
    Span best;
    if (index == 0 || index >= files_.size())
        return best;
    // Directly, or else through some import; modules are loaded depth first, so that is
    // the last direct import loaded before it.
    size_t bestIndex = 0;
    for (const Use& use : uses_)
        for (size_t i = 1; i <= index; ++i)
            if (files_[i].module == use.module && i > bestIndex) {
                best = use.span;
                bestIndex = i;
            }
    return best;
}

const Occurrence* Analysis::occurrenceAt(uint32_t offset) const {
    auto after =
        std::upper_bound(occurrences_.begin(), occurrences_.end(), offset,
                         [](uint32_t at, const Occurrence& o) { return at < o.span.begin; });
    // The cursor counts as on a name when it is right behind it.
    while (after != occurrences_.begin()) {
        --after;
        if (offset <= after->span.end)
            return &*after;
        if (after->span.begin + 4096 < offset)
            break;
    }
    return nullptr;
}

std::string Analysis::hover(uint32_t offset) const {
    if (const Occurrence* found = occurrenceAt(offset)) {
        std::string out = "```anvil\n" + found->text + "\n```";
        return found->doc.empty() ? out : out + "\n\n" + found->doc;
    }
    for (Span keyword : keywords_)
        if (keyword.begin <= offset && offset <= keyword.end)
            for (const KeywordDoc& entry : keywordDocs())
                if (entry.word == sources_.text(keyword))
                    return std::string(entry.doc);
    return {};
}

// ---------------------------------------------------------------------------
// Completion
// ---------------------------------------------------------------------------

namespace {

// Stands in for the name being typed, so that the file parses.
const std::string Marker = "anvil_completion_marker";

/// The expression in front of the '.' at `dot`: names, calls, indexing and '^'.
size_t chainStart(std::string_view text, size_t dot) {
    size_t at = dot;
    while (at > 0) {
        char c = text[at - 1];
        if (c == ')' || c == ']') {
            int depth = 0;
            do {
                char inner = text[--at];
                depth += (inner == ')' || inner == ']') - (inner == '(' || inner == '[');
                if (inner == '\n')
                    return dot;
            } while (at > 0 && depth > 0);
        } else if (isWordChar(c) || c == '^' || c == '.') {
            --at;
        } else {
            break;
        }
    }
    while (at < dot && text[at] == '^')
        ++at;
    return at;
}

/// What could stand in place of the marker at `at`.
std::vector<Completion> namesAt(size_t at, const fs::path& file, const std::string& text,
                                const Buffers& buffers) {
    std::vector<Completion> out;
    std::string ignored; // publishing diagnostics reports it
    auto answer = buffers.ask("names", file, text, ignored, uint32_t(at));
    if (!answer)
        return out;
    // Innermost first, so that a shadowed name shows the right declaration.
    std::set<std::string> seen{Marker};
    for (const Json& name : (*answer)["names"].array())
        if (seen.insert(name["name"].str()).second)
            out.push_back({name["name"].str(), completionKind(name["kind"].str()),
                           name["detail"].str(), name["doc"].str(), !name["pointer"].isNull()});
    return out;
}

bool holdsModules(const fs::path& dir) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".anv")
            return true;
    return false;
}

/// The next part of the module path `prefix`: files and directories under every
/// directory that imports are looked for in.
std::vector<Completion> modulePaths(const std::string& prefix, const fs::path& file,
                                    const std::string& text, const Buffers& buffers) {
    std::vector<Completion> out;
    std::string ignored;
    auto answer = buffers.ask("index", file, text, ignored);
    if (!answer)
        return out;

    fs::path relative;
    size_t start = 0;
    for (size_t dot; (dot = prefix.find('.', start)) != std::string::npos; start = dot + 1)
        relative /= prefix.substr(start, dot - start);

    std::set<std::string> names;
    for (const Json& dir : (*answer)["searchDirs"].array()) {
        std::error_code ec;
        for (fs::directory_iterator it(fs::path(dir.str()) / relative, ec), end; !ec && it != end;
             it.increment(ec)) {
            fs::path name = it->path().filename();
            bool isModule = it->path().extension() == ".anv";
            bool isDir = holdsModules(it->path());
            std::string label = isModule ? name.stem().string() : name.string();
            bool isName = std::all_of(label.begin(), label.end(), isWordChar) && !label.empty();
            if (isName && (isModule || isDir))
                names.insert(label);
        }
    }
    for (const std::string& name : names)
        out.push_back({name, Completion::Module, "module", ""});
    return out;
}

} // namespace

std::vector<Completion> Analysis::complete(const fs::path& file, const std::string& text,
                                           uint32_t offset, const Buffers& buffers) {
    size_t begin = std::min<size_t>(offset, text.size()), end = begin;
    size_t line = text.rfind('\n', begin == 0 ? 0 : begin - 1);
    line = line == std::string::npos || begin == 0 ? 0 : line + 1;
    while (begin > line && isWordChar(text[begin - 1]))
        --begin;
    while (end < text.size() && isWordChar(text[end]))
        ++end;
    std::string before = text.substr(line, begin - line);

    // Nothing to offer in a comment or a string.
    bool quoted = false;
    for (size_t i = 0; i < before.size(); ++i) {
        if (before[i] == '\\' && quoted)
            ++i;
        else if (before[i] == '"')
            quoted = !quoted;
        else if (before[i] == '#' && !quoted)
            return {};
    }
    if (quoted)
        return {};

    if (std::string start = trimmed(before); start.rfind("use ", 0) == 0 || start == "use")
        return modulePaths(trimmed(start.substr(3)), file, text, buffers);

    std::string patched = text.substr(0, begin) + Marker + text.substr(end);
    std::vector<Completion> found = namesAt(begin, file, patched, buffers);
    bool isMember = begin > line && text[begin - 1] == '.';
    if (!isMember) {
        for (const KeywordDoc& entry : keywordDocs())
            found.push_back({std::string(entry.word), Completion::Keyword,
                             entry.isType ? "type" : "", std::string(entry.doc)});
    } else if (found.empty()) {
        // The line around the cursor did not parse. Put the expression in question on a
        // line of its own, and keep the block this line opens or closes.
        size_t lineEnd = std::min(text.find('\n', end), text.size());
        size_t start = chainStart(text, begin - 1);
        std::string rest = trimmed(std::string_view(text).substr(end, lineEnd - end));
        std::string alone = trimmed(before).rfind('}', 0) == 0 ? "} \n" : "";
        alone += text.substr(start, begin - start);
        size_t at = line + alone.size();
        alone += Marker + "\n";
        if (!rest.empty() && rest.back() == '{')
            alone += "if true {";
        found = namesAt(at, file, text.substr(0, line) + alone + text.substr(lineEnd), buffers);
    }
    return found;
}

} // namespace anvil::lsp
