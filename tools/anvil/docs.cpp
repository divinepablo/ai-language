#include "docs.hpp"

#include "compiler.hpp"

#include "anvil/diagnostics/source_manager.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <set>

namespace anvil::tool {

namespace {

std::string_view trimmed(std::string_view text) {
    size_t begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string_view::npos)
        return {};
    return text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1);
}

std::string escaped(std::string_view text) {
    std::string out;
    for (char c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            out += c;
        }
    }
    return out;
}

/// What the page shows of a public declaration: its source up to the body.
struct Entry {
    std::string name;
    std::string doc;
    Range signature;
};

struct Module {
    std::string name;
    std::string doc;
    std::string text;
    std::vector<Token> tokens;
    std::vector<Entry> entries;
    std::map<std::string, std::string> aliases; // import name -> module name
    std::set<std::string> symbols;
};

/// What the compiler says about a file; nullopt, with the reason in `errors`, if it does
/// not parse. Counts what is wrong in `errorCount`.
std::optional<Module> readModule(const std::filesystem::path& path, std::string& errors,
                                 size_t& errorCount) {
    std::string error;
    auto outline = ask("outline", path, error);
    // Offsets count from behind a byte order mark, which this knows to skip.
    SourceManager sources;
    auto file = sources.addFileFromDisk(path.string());
    if (!outline || !file) {
        errors += "anvil: " + (outline ? "cannot read " + path.string() : error) + "\n";
        return std::nullopt;
    }
    if (hasErrors(*outline)) {
        errors += errorText(*outline);
        errorCount += (*outline)["diagnostics"].array().size();
        return std::nullopt;
    }
    Module module;
    const Json& unit = (*outline)["files"].at(0);
    module.name = unit["module"].str();
    module.doc = (*outline)["doc"].str();
    module.text = sources.contents(*file);
    for (Token& token : tokensOf(*outline))
        if (std::string_view text = token.range.of(module.text); !text.empty() && text != "\n")
            module.tokens.push_back(std::move(token));
    for (const Json& use : unit["uses"].array()) {
        const std::string& name = use["module"].str();
        module.aliases[name.substr(name.rfind('.') + 1)] = name;
    }
    for (const Json& declaration : (*outline)["declarations"].array()) {
        if (declaration["public"].isNull())
            continue;
        Entry entry{declaration["name"].str(), declaration["doc"].str(),
                    Range(declaration["span"])};
        entry.signature.begin = Range(declaration["nameSpan"]).begin; // without 'pub'
        if (!declaration["body"].isNull())
            entry.signature.end = Range(declaration["body"]).begin;
        module.symbols.insert(entry.name);
        module.entries.push_back(std::move(entry));
    }
    return module;
}

class Renderer {
  public:
    bool load(const std::vector<DocGroup>& groups, std::string& errors);
    std::string page(const std::string& title) const;

  private:
    struct Group {
        std::string heading;
        std::vector<Module> modules;
    };

    std::string link(const Module& from, std::string_view reference) const;
    std::string code(const Module& module, Range range, std::string_view declared) const;
    std::string inlineText(const Module& module, std::string_view text) const;
    std::string prose(const Module& module, const std::string& comment) const;
    void addModule(const Module& module, std::string& nav, std::string& body) const;

    std::vector<Group> groups_;
    std::map<std::string, std::set<std::string>> symbols_; // by module name
};

bool Renderer::load(const std::vector<DocGroup>& groups, std::string& errors) {
    size_t errorCount = 0;
    for (const DocGroup& group : groups) {
        Group loaded{group.heading, {}};
        for (const std::filesystem::path& path : group.files) {
            auto module = readModule(path, errors, errorCount);
            if (!module)
                continue;
            symbols_[module->name] = module->symbols;
            loaded.modules.push_back(std::move(*module));
        }
        std::sort(loaded.modules.begin(), loaded.modules.end(),
                  [](const Module& a, const Module& b) { return a.name < b.name; });
        groups_.push_back(std::move(loaded));
    }
    errors += errorTotal(errorCount);
    return errors.empty();
}

/// The anchor that `name`, `alias.name`, `a.b.name` or `a.b` refers to; empty if none.
std::string Renderer::link(const Module& from, std::string_view reference) const {
    if (from.symbols.count(std::string(reference)))
        return from.name + "." + std::string(reference);
    size_t dot = reference.rfind('.');
    if (dot != std::string_view::npos) {
        std::string module(reference.substr(0, dot)), name(reference.substr(dot + 1));
        if (auto alias = from.aliases.find(module); alias != from.aliases.end())
            module = alias->second;
        auto found = symbols_.find(module);
        if (found != symbols_.end() && found->second.count(name))
            return module + "." + name;
    }
    return symbols_.count(std::string(reference)) ? std::string(reference) : "";
}

/// Source text as HTML: keywords and comments marked, names linked to where they are
/// declared. `declared` is the name this code declares.
std::string Renderer::code(const Module& module, Range range, std::string_view declared) const {
    std::string_view text = module.text;
    std::string out;
    uint32_t at = range.begin;
    auto gap = [&](uint32_t end) { // whitespace and comments
        while (at < end) {
            size_t hash = std::min<size_t>(text.find('#', at), end);
            out += escaped(text.substr(at, hash - at));
            size_t stop = std::min<size_t>(text.find('\n', hash), end);
            if (hash < end)
                out += "<i>" + escaped(text.substr(hash, stop - hash)) + "</i>";
            at = static_cast<uint32_t>(hash < end ? stop : end);
        }
    };

    std::vector<Token> tokens;
    for (const Token& token : module.tokens)
        if (token.range.begin >= range.begin && token.range.end <= range.end)
            tokens.push_back(token);

    for (size_t i = 0; i < tokens.size(); ++i) {
        const Token& token = tokens[i];
        gap(token.range.begin);
        std::string_view word = token.range.of(text);
        std::string target;
        if (token.is("Identifier")) {
            bool names = i + 1 < tokens.size() && tokens[i + 1].is("Colon"); // field, parameter
            if (i >= 2 && tokens[i - 1].is("Dot"))
                target = link(module, std::string(tokens[i - 2].range.of(text)) + "." +
                                          std::string(word));
            else if (!names && word != declared)
                target = link(module, word);
        }
        if (!target.empty())
            out += "<a href=\"#" + escaped(target) + "\">" + escaped(word) + "</a>";
        else if (!token.is("Identifier") && std::isalpha(static_cast<unsigned char>(word[0])))
            out += "<b>" + escaped(word) + "</b>";
        else
            out += escaped(word);
        at = token.range.end;
    }
    size_t end = text.substr(0, range.end).find_last_not_of(" \t\r\n") + 1;
    if (end > at)
        gap(static_cast<uint32_t>(end));
    return out;
}

/// Text with `code` in backquotes, linked when it names something in the reference.
std::string Renderer::inlineText(const Module& module, std::string_view text) const {
    std::string out;
    while (true) {
        size_t open = text.find('`');
        size_t close = open == std::string_view::npos ? open : text.find('`', open + 1);
        if (close == std::string_view::npos)
            return out + escaped(text);
        std::string_view inside = text.substr(open + 1, close - open - 1);
        std::string target = link(module, inside);
        out += escaped(text.substr(0, open)) + "<code>";
        out += target.empty() ? escaped(inside)
                              : "<a href=\"#" + escaped(target) + "\">" + escaped(inside) + "</a>";
        out += "</code>";
        text.remove_prefix(close + 1);
    }
}

/// Paragraphs, "- " lists, and code indented by four spaces.
std::string Renderer::prose(const Module& module, const std::string& comment) const {
    enum class Kind { None, Paragraph, Item, Code };
    std::string out, block;
    Kind kind = Kind::None;
    bool inList = false;
    auto flush = [&](Kind next) {
        if (kind == Kind::Paragraph)
            out += "<p>" + inlineText(module, block) + "</p>\n";
        else if (kind == Kind::Item)
            out += "<li>" + inlineText(module, block) + "</li>\n";
        else if (kind == Kind::Code)
            out += "<pre>" + escaped(std::string(block, 0, block.find_last_not_of('\n') + 1)) +
                   "</pre>\n";
        block.clear();
        if (inList != (next == Kind::Item))
            out += inList ? "</ul>\n" : "<ul>\n";
        inList = next == Kind::Item;
        kind = next;
    };
    size_t begin = 0;
    while (begin <= comment.size()) {
        size_t end = std::min(comment.find('\n', begin), comment.size());
        std::string line = comment.substr(begin, end - begin);
        begin = end + 1;
        if (trimmed(line).empty()) {
            if (kind == Kind::Code)
                block += "\n";
            else
                flush(Kind::None);
        } else if (line.rfind("    ", 0) == 0 && kind != Kind::Paragraph && kind != Kind::Item) {
            if (kind != Kind::Code)
                flush(Kind::Code);
            block += line.substr(4) + "\n";
        } else if (line.rfind("- ", 0) == 0) {
            flush(Kind::Item);
            block = line.substr(2);
        } else {
            if (kind != Kind::Paragraph && kind != Kind::Item)
                flush(Kind::Paragraph);
            block += (block.empty() ? "" : " ") + std::string(trimmed(line));
        }
    }
    flush(Kind::None);
    return out;
}

void Renderer::addModule(const Module& module, std::string& nav, std::string& body) const {
    std::string documented, others, names;
    for (const Entry& entry : module.entries) {
        std::string anchor = escaped(module.name + "." + entry.name);
        std::string item = "<div class=\"item\" id=\"" + anchor + "\"><pre class=\"sig\">" +
                           code(module, entry.signature, entry.name) + "</pre>\n" +
                           prose(module, entry.doc) + "</div>\n";
        if (entry.doc.empty()) {
            others += item;
            continue;
        }
        documented += item;
        names += "<li><a href=\"#" + anchor + "\">" + escaped(entry.name) + "</a></li>\n";
    }
    std::string intro = prose(module, module.doc);
    if (intro.empty() && documented.empty() && others.empty())
        return;
    std::string name = escaped(module.name);
    nav += "<li><a class=\"module\" href=\"#" + name + "\">" + name + "</a><ul>\n" + names +
           "</ul></li>\n";
    body += "<section id=\"" + name + "\"><h2>" + name + "</h2>\n<div class=\"intro\">" + intro +
            "</div>\n" + documented;
    if (!others.empty())
        body += std::string(documented.empty() ? "<details open>" : "<details>") +
                "<summary>Without documentation</summary>\n" + others + "</details>\n";
    body += "</section>\n";
}

// The page works from a file:// address, so everything is inline and nothing is fetched.
constexpr const char* PageStyle = R"css(
:root { color-scheme: light dark;
  --text: light-dark(#1c1e21, #e4e4e2); --dim: light-dark(#5b626b, #a0a5ab);
  --page: light-dark(#fff, #17181a); --panel: light-dark(#f5f6f7, #1f2123);
  --line: light-dark(#dcdfe3, #34373b); --accent: light-dark(#9a3b12, #f0a070); }
* { box-sizing: border-box; }
body { margin: 0; display: grid; grid-template-columns: 17rem minmax(0, 1fr);
  font: 16px/1.55 system-ui, sans-serif; color: var(--text); background: var(--page); }
a { color: var(--accent); text-decoration: none; }
a:hover { text-decoration: underline; }
nav { position: sticky; top: 0; height: 100vh; overflow-y: auto; padding: 1.25rem;
  background: var(--panel); border-right: 1px solid var(--line); }
nav h1 { font-size: 1.1rem; margin: 0 0 .75rem; }
nav h2 { font-size: .8rem; color: var(--dim); margin: 1.25rem 0 .25rem; }
nav ul { list-style: none; margin: 0; padding: 0; }
nav ul ul { padding-left: .9rem; font-size: .9rem; }
nav li a { display: block; padding: .15rem 0; overflow-wrap: anywhere; }
nav ul ul a { color: var(--text); }
nav a.module { font-weight: 600; }
input { width: 100%; padding: .5rem .6rem; font: inherit; color: inherit;
  background: var(--page); border: 1px solid var(--line); border-radius: 6px; }
main { padding: 1.5rem 2.5rem 6rem; max-width: 56rem; }
section { margin-bottom: 3.5rem; }
section > h2 { font-size: 1.6rem; margin: 0 0 .5rem; }
.item { margin: 1.5rem 0; }
.item, section { scroll-margin-top: 1rem; }
.item:target > .sig { border-color: var(--accent); }
.item > :not(.sig) { margin-left: .9rem; }
p, ul { margin: .5rem 0; max-width: 42rem; }
pre, code { font: .9em/1.5 ui-monospace, "Cascadia Code", Menlo, Consolas, monospace; }
pre { margin: .5rem 0; padding: .6rem .9rem; overflow-x: auto; background: var(--panel);
  border: 1px solid var(--line); border-radius: 6px; }
pre i { font-style: normal; color: var(--dim); }
summary { cursor: pointer; color: var(--dim); }
[hidden] { display: none !important; }
@media (max-width: 48rem) {
  body { display: block; }
  nav { position: static; height: auto; max-height: 45vh; border-right: 0;
    border-bottom: 1px solid var(--line); }
  main { padding: 1rem 1.25rem 4rem; }
}
)css";

constexpr const char* PageScript = R"js(
const search = document.querySelector('input'), none = document.getElementById('none');
const entries = [...document.querySelectorAll('.item')].map(item => ({
  item, text: (item.id + ' ' + item.textContent).toLowerCase(),
  link: document.querySelector('nav a[href="#' + CSS.escape(item.id) + '"]')?.parentElement }));
function filter() {
  const words = search.value.toLowerCase().split(/\s+/).filter(Boolean);
  let any = false;
  for (const { item, text, link } of entries) {
    const shown = words.every(word => text.includes(word));
    any ||= shown;
    item.hidden = !shown;
    if (link) link.hidden = !shown;
  }
  for (const section of document.querySelectorAll('section')) {
    const found = !!section.querySelector('.item:not([hidden])');
    section.hidden = words.length > 0 && !found;
    section.querySelector('.intro').hidden = words.length > 0;
    document.querySelector('nav a.module[href="#' + CSS.escape(section.id) + '"]')
      .parentElement.hidden = section.hidden;
    const rest = section.querySelector('details');
    if (rest) {
      rest.open ||= words.length > 0;
      rest.hidden = !rest.querySelector('.item:not([hidden])');
    }
  }
  none.hidden = any || !words.length;
}
function reveal() {
  const target = document.getElementById(decodeURIComponent(location.hash.slice(1)));
  if (!target) return;
  if (target.closest('[hidden]')) { search.value = ''; filter(); }
  const rest = target.closest('details');
  if (rest) rest.open = true;
  target.scrollIntoView();
}
search.addEventListener('input', filter);
addEventListener('hashchange', reveal);
addEventListener('keydown', event => {
  if (event.key === '/' && document.activeElement !== search) {
    event.preventDefault();
    search.focus();
  } else if (event.key === 'Escape' && document.activeElement === search) {
    search.value = '';
    filter();
  }
});
filter();
reveal();
)js";

std::string Renderer::page(const std::string& title) const {
    std::string nav, body;
    for (const Group& group : groups_) {
        std::string list;
        for (const Module& module : group.modules)
            addModule(module, list, body);
        if (!list.empty())
            nav += "<h2>" + escaped(group.heading) + "</h2>\n<ul>\n" + list + "</ul>\n";
    }
    return "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
           "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n<title>" +
           escaped(title) + "</title>\n<style>" + PageStyle +
           "</style>\n</head>\n<body>\n<nav>\n<h1>" + escaped(title) +
           "</h1>\n<input type=\"search\" placeholder=\"Search (press /)\" "
           "aria-label=\"Search\">\n" +
           nav + "</nav>\n<main>\n<p id=\"none\" hidden>Nothing matches.</p>\n" + body +
           "</main>\n<script>" + PageScript + "</script>\n</body>\n</html>\n";
}

} // namespace

std::optional<std::string> renderDocs(const std::string& title, const std::vector<DocGroup>& groups,
                                      std::string& errors) {
    Renderer renderer;
    if (!renderer.load(groups, errors))
        return std::nullopt;
    return renderer.page(title);
}

} // namespace anvil::tool
