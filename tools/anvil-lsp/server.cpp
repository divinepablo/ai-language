// anvil-lsp: the Anvil language server, speaking the Language Server Protocol over
// stdin and stdout. All knowledge of Anvil is in analysis.cpp; this file is protocol.

#include "analysis.hpp"
#include "format.hpp"
#include "json.hpp"

#include "anvil/platform/platform.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace anvil::lsp {

namespace fs = std::filesystem;

namespace {

// ---------------------------------------------------------------------------
// Transport
// ---------------------------------------------------------------------------

/// Reads one message body; nullopt at end of input.
std::optional<std::string> readMessage() {
    size_t length = 0;
    std::string line;
    for (;;) {
        int c = std::fgetc(stdin);
        if (c == EOF)
            return std::nullopt;
        if (c != '\n') {
            if (c != '\r')
                line += char(c);
            continue;
        }
        if (line.empty() && length > 0)
            break;
        const std::string header = "Content-Length:";
        if (line.compare(0, header.size(), header) == 0)
            length = std::strtoul(line.c_str() + header.size(), nullptr, 10);
        line.clear();
    }
    std::string body(length, '\0');
    if (std::fread(body.data(), 1, length, stdin) != length)
        return std::nullopt;
    return body;
}

void send(Json::Object message) {
    message["jsonrpc"] = "2.0";
    std::string body = Json(std::move(message)).dump();
    std::printf("Content-Length: %zu\r\n\r\n", body.size());
    std::fwrite(body.data(), 1, body.size(), stdout);
    std::fflush(stdout);
}

/// Messages waiting to be handled. Reading happens on its own thread, so the server can
/// see that more edits are on their way before it spends time on diagnostics.
class Inbox {
  public:
    void push(std::optional<std::string> message) {
        std::lock_guard lock(mutex_);
        messages_.push_back(std::move(message));
        ready_.notify_one();
    }
    std::optional<std::string> pop() {
        std::unique_lock lock(mutex_);
        ready_.wait(lock, [&] { return !messages_.empty(); });
        auto message = std::move(messages_.front());
        messages_.pop_front();
        return message;
    }
    bool empty() {
        std::lock_guard lock(mutex_);
        return messages_.empty();
    }

  private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::optional<std::string>> messages_;
};

// ---------------------------------------------------------------------------
// Paths and positions
// ---------------------------------------------------------------------------

std::string uriToPath(const std::string& uri) {
    std::string text = uri.rfind("file://", 0) == 0 ? uri.substr(7) : uri;
    std::string path;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
            path += char(std::strtol(text.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else {
            path += text[i];
        }
    }
    // file:///C:/x -> C:/x
    if (path.size() > 2 && path[0] == '/' && path[2] == ':')
        path.erase(0, 1);
    return path;
}

std::string pathToUri(const fs::path& path) {
    std::error_code ec;
    std::string text = fs::weakly_canonical(path, ec).generic_string();
    std::string uri = text.empty() || text[0] != '/' ? "file:///" : "file://";
    for (unsigned char c : text) {
        if (std::isalnum(c) ||
            (c < 0x80 && std::string_view("/-_.~").find(char(c)) != std::string_view::npos)) {
            uri += char(c);
        } else {
            char buffer[4];
            std::snprintf(buffer, sizeof buffer, "%%%02X", c);
            uri += buffer;
        }
    }
    return uri;
}

/// UTF-16 units in a piece of UTF-8, which is how the protocol counts columns.
uint32_t utf16Length(std::string_view text) {
    uint32_t units = 0;
    for (unsigned char c : text)
        units += (c & 0xC0) == 0x80 ? 0 : c >= 0xF0 ? 2 : 1;
    return units;
}

uint32_t offsetOf(std::string_view text, const Json& position) {
    size_t at = 0;
    for (double line = position["line"].number(); line > 0; --line) {
        size_t next = text.find('\n', at);
        if (next == std::string_view::npos)
            return uint32_t(text.size());
        at = next + 1;
    }
    double units = position["character"].number();
    while (units > 0 && at < text.size() && text[at] != '\n' && text[at] != '\r') {
        size_t begin = at++;
        while (at < text.size() && (text[at] & 0xC0) == 0x80)
            ++at;
        units -= utf16Length(text.substr(begin, at - begin));
    }
    return uint32_t(at);
}

Json positionOf(const SourceManager& sources, FileID file, uint32_t offset) {
    LineCol at = sources.lineCol(file, offset);
    std::string_view before = sources.text({file, offset - (at.col - 1), offset});
    return Json::Object{{"line", at.line - 1}, {"character", utf16Length(before)}};
}

Json rangeOf(const SourceManager& sources, Span span) {
    return Json::Object{{"start", positionOf(sources, span.file, span.begin)},
                        {"end", positionOf(sources, span.file, span.end)}};
}

// ---------------------------------------------------------------------------
// Server
// ---------------------------------------------------------------------------

class Server {
  public:
    int run() {
        std::thread([this] {
            for (;;) {
                auto message = readMessage();
                bool last = !message;
                inbox_.push(std::move(message));
                if (last)
                    return;
            }
        }).detach();

        while (auto text = inbox_.pop()) {
            auto message = Json::parse(*text);
            if (message && (*message)["method"].str() == "exit")
                return shutdown_ ? 0 : 1;
            if (message)
                handle(*message);
            if (inbox_.empty())
                publishPending();
        }
        return 1; // the editor went away without saying so
    }

  private:
    struct Document {
        std::string uri;
        fs::path path;
        std::string text;
        bool pending = true; // diagnostics are out of date
        std::unique_ptr<Analysis> analysis;
    };

    static std::string keyOf(const fs::path& path) {
        std::error_code ec;
        fs::path canonical = fs::weakly_canonical(path, ec);
        return (ec ? path : canonical).generic_string();
    }

    Overlay overlay() const {
        return [this](const fs::path& path) -> std::optional<std::string> {
            auto it = documents_.find(keyOf(path));
            return it == documents_.end() ? std::nullopt : std::optional(it->second.text);
        };
    }

    Document* documentFor(const Json& params) {
        auto it = documents_.find(keyOf(uriToPath(params["textDocument"]["uri"].str())));
        return it == documents_.end() ? nullptr : &it->second;
    }

    const Analysis& analysisOf(Document& document) {
        if (!document.analysis)
            document.analysis = std::make_unique<Analysis>(document.path, document.text, overlay());
        return *document.analysis;
    }

    /// Any file can import any other, so one edit makes every open file out of date.
    void invalidate() {
        for (auto& [key, document] : documents_) {
            document.pending = true;
            document.analysis.reset();
        }
    }

    void handle(const Json& message) {
        const std::string& method = message["method"].str();
        const Json& params = message["params"];
        if (message["id"].isNull()) {
            notification(method, params);
            return;
        }
        if (method.empty())
            return; // a response; this server sends no requests
        Json::Object reply{{"id", message["id"]}};
        if (method == "initialize")
            reply["result"] = capabilities();
        else if (method == "shutdown")
            reply["result"] = shutdown();
        else if (method == "textDocument/hover")
            reply["result"] = hover(params);
        else if (method == "textDocument/definition")
            reply["result"] = definition(params);
        else if (method == "textDocument/documentHighlight")
            reply["result"] = highlights(params);
        else if (method == "textDocument/documentSymbol")
            reply["result"] = symbols(params);
        else if (method == "textDocument/completion")
            reply["result"] = completion(params);
        else if (method == "textDocument/formatting")
            reply["result"] = formatting(params);
        else
            reply["error"] =
                Json::Object{{"code", -32601}, {"message", "unsupported method: " + method}};
        send(std::move(reply));
    }

    void notification(const std::string& method, const Json& params) {
        const Json& item = params["textDocument"];
        if (method == "textDocument/didOpen") {
            const std::string& uri = item["uri"].str();
            fs::path path = uriToPath(uri);
            documents_[keyOf(path)] = Document{uri, path, item["text"].str()};
        } else if (method == "textDocument/didChange") {
            Document* document = documentFor(params);
            const Json::Array& changes = params["contentChanges"].array();
            if (!document || changes.empty())
                return;
            document->text = changes.back()["text"].str();
        } else if (method == "textDocument/didClose") {
            publish(item["uri"].str(), {});
            documents_.erase(keyOf(uriToPath(item["uri"].str())));
        } else if (method != "textDocument/didSave" &&
                   method != "workspace/didChangeWatchedFiles") {
            return;
        }
        invalidate();
    }

    Json shutdown() {
        shutdown_ = true;
        return {};
    }

    static Json capabilities() {
        return Json::Object{
            {"serverInfo", Json::Object{{"name", "anvil-lsp"}}},
            {"capabilities",
             Json::Object{
                 {"textDocumentSync", Json::Object{{"openClose", true},
                                                   {"change", 1}, // whole documents
                                                   {"save", true}}},
                 {"hoverProvider", true},
                 {"definitionProvider", true},
                 {"documentHighlightProvider", true},
                 {"documentSymbolProvider", true},
                 {"documentFormattingProvider", true},
                 {"completionProvider", Json::Object{{"triggerCharacters", Json::Array{"."}}}},
             }}};
    }

    // -- diagnostics ----------------------------------------------------------

    static void publish(const std::string& uri, Json::Array diagnostics) {
        send({{"method", "textDocument/publishDiagnostics"},
              {"params", Json::Object{{"uri", uri}, {"diagnostics", std::move(diagnostics)}}}});
    }

    void publishPending() {
        for (auto& [key, document] : documents_) {
            if (!document.pending)
                continue;
            document.pending = false;
            const Analysis& analysis = analysisOf(document);
            Json::Array diagnostics;
            for (const Diagnostic& d : analysis.diagnostics().diagnostics())
                diagnostics.push_back(convert(document, analysis, d));
            publish(document.uri, std::move(diagnostics));
        }
    }

    Json locationOf(const Document& document, const Analysis& analysis, Span span) const {
        std::string uri = document.uri;
        if (span.file != analysis.rootFile()) {
            fs::path path(analysis.sources().fileName(span.file));
            auto open = documents_.find(keyOf(path));
            uri = open != documents_.end() ? open->second.uri : pathToUri(path);
        }
        return Json::Object{{"uri", uri}, {"range", rangeOf(analysis.sources(), span)}};
    }

    Json convert(const Document& document, const Analysis& analysis, const Diagnostic& d) const {
        std::string message = d.message;
        for (const std::string& help : d.helps)
            message += "\nhelp: " + help;

        Json::Array related;
        auto addRelated = [&](Span span, const std::string& text) {
            if (span.isValid())
                related.push_back(Json::Object{{"location", locationOf(document, analysis, span)},
                                               {"message", text}});
        };
        Span span = d.span;
        if (span.isValid() && span.file != analysis.rootFile()) {
            // An error in an imported file is shown where this file imports it.
            addRelated(span, d.message);
            const ast::UseDecl* use = analysis.importOf(span.file);
            message = "error in an imported module: " + message;
            span = use ? use->span : Span{};
        }
        for (const Note& note : d.notes)
            addRelated(note.span, note.message);

        if (!span.isValid())
            span = {analysis.rootFile(), 0, 0};
        Json::Object out{{"range", rangeOf(analysis.sources(), span)},
                         {"severity", d.severity == Severity::Error     ? 1
                                      : d.severity == Severity::Warning ? 2
                                                                        : 3},
                         {"source", "anvil"},
                         {"message", message}};
        if (d.code)
            out["code"] = codeName(*d.code);
        if (!related.empty())
            out["relatedInformation"] = std::move(related);
        return out;
    }

    // -- requests -------------------------------------------------------------

    Json hover(const Json& params) {
        Document* document = documentFor(params);
        if (!document)
            return {};
        const Analysis& analysis = analysisOf(*document);
        uint32_t offset = offsetOf(document->text, params["position"]);
        std::string text = analysis.hover(offset);
        if (text.empty())
            return {};
        Json::Object out{{"contents", Json::Object{{"kind", "markdown"}, {"value", text}}}};
        if (const Occurrence* found = analysis.occurrenceAt(offset))
            out["range"] = rangeOf(analysis.sources(), found->span);
        return out;
    }

    Json definition(const Json& params) {
        Document* document = documentFor(params);
        if (!document)
            return {};
        const Analysis& analysis = analysisOf(*document);
        const Occurrence* found =
            analysis.occurrenceAt(offsetOf(document->text, params["position"]));
        if (!found || !found->definition.isValid())
            return {};
        return locationOf(*document, analysis, found->definition);
    }

    Json highlights(const Json& params) {
        Document* document = documentFor(params);
        if (!document)
            return {};
        const Analysis& analysis = analysisOf(*document);
        const Occurrence* found =
            analysis.occurrenceAt(offsetOf(document->text, params["position"]));
        if (!found || !found->definition.isValid())
            return {};
        Json::Array out;
        for (const Occurrence& other : analysis.occurrences())
            if (other.definition == found->definition)
                out.push_back(Json::Object{{"range", rangeOf(analysis.sources(), other.span)}});
        return out;
    }

    Json symbols(const Json& params) {
        Document* document = documentFor(params);
        if (!document)
            return {};
        const Analysis& analysis = analysisOf(*document);
        const SourceManager& sources = analysis.sources();
        // Values are the protocol's SymbolKind.
        auto symbol = [&](const std::string& name, int kind, Span whole, Span nameSpan,
                          Json::Array children = {}) {
            return Json(Json::Object{{"name", name},
                                     {"kind", kind},
                                     {"range", rangeOf(sources, Span::merge(whole, nameSpan))},
                                     {"selectionRange", rangeOf(sources, nameSpan)},
                                     {"children", std::move(children)}});
        };
        auto field = [&](const ast::FieldDef& f) {
            return symbol(f.name, 8, f.type.span, f.nameSpan);
        };

        Json::Array out;
        for (const ast::Decl& decl : analysis.file()->decls) {
            if (const auto* fn = std::get_if<ast::FnDecl>(&decl.node)) {
                out.push_back(symbol(fn->name, 12, decl.span, fn->nameSpan));
            } else if (const auto* s = std::get_if<ast::StructDecl>(&decl.node)) {
                Json::Array children;
                for (const ast::FieldDef& f : s->fields)
                    children.push_back(field(f));
                out.push_back(symbol(s->name, 23, decl.span, s->nameSpan, std::move(children)));
            } else if (const auto* c = std::get_if<ast::ChoiceDecl>(&decl.node)) {
                Json::Array children;
                for (const ast::ChoiceCase& one : c->cases)
                    children.push_back(symbol(one.name, 22, one.nameSpan, one.nameSpan));
                out.push_back(symbol(c->name, 10, decl.span, c->nameSpan, std::move(children)));
            } else if (const auto* k = std::get_if<ast::ConstDecl>(&decl.node)) {
                out.push_back(symbol(k->name, 14, decl.span, k->nameSpan));
            } else if (const auto* g = std::get_if<ast::GlobalDecl>(&decl.node)) {
                out.push_back(symbol(g->decl.name, 13, decl.span, g->decl.nameSpan));
            }
        }
        // A name lost to a syntax error has nothing to select.
        std::erase_if(out, [](const Json& s) { return s["name"].str().empty(); });
        return out;
    }

    Json completion(const Json& params) {
        Document* document = documentFor(params);
        if (!document)
            return {};
        uint32_t offset = offsetOf(document->text, params["position"]);
        // The '.' in front of a member, for turning 'p.' into 'p^.'.
        size_t dot = std::min<size_t>(offset, document->text.size());
        while (dot > 0 && document->text[dot - 1] != '.')
            --dot;

        Json::Array out;
        for (Completion& c :
             Analysis::complete(document->path, document->text, offset, overlay())) {
            Json::Object item{{"label", c.label}, {"kind", int(c.kind)}};
            if (!c.detail.empty())
                item["detail"] = std::move(c.detail);
            if (!c.doc.empty())
                item["documentation"] =
                    Json::Object{{"kind", "markdown"}, {"value", std::move(c.doc)}};
            if (c.kind == Completion::Keyword)
                item["sortText"] = "~" + c.label; // after the program's own names
            if (c.needsDeref && dot > 0) {
                SourceManager sources;
                FileID file = sources.addFile("", document->text);
                uint32_t at = uint32_t(dot - 1);
                item["additionalTextEdits"] = Json::Array{
                    Json::Object{{"range", rangeOf(sources, {file, at, at})}, {"newText", "^"}}};
            }
            out.push_back(std::move(item));
        }
        return out;
    }

    Json formatting(const Json& params) {
        Document* document = documentFor(params);
        if (!document)
            return {};
        SourceManager sources;
        DiagnosticEngine diags(sources);
        FileID file = sources.addFile(document->path.string(), document->text);
        auto formatted = tool::formatSource(sources, file, diags);
        if (!formatted || *formatted == document->text)
            return Json::Array{}; // the diagnostics already say what is wrong
        Span whole{file, 0, uint32_t(document->text.size())};
        return Json::Array{
            Json::Object{{"range", rangeOf(sources, whole)}, {"newText", *formatted}}};
    }

    Inbox inbox_;
    std::unordered_map<std::string, Document> documents_;
    bool shutdown_ = false;
};

} // namespace

} // namespace anvil::lsp

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) != "--stdio") {
        std::fputs("anvil-lsp: the Anvil language server.\n\n"
                   "Editors start it and talk to it over stdin and stdout. It takes no options.\n",
                   argc == 2 && std::string(argv[1]) == "--help" ? stdout : stderr);
        return argc == 2 && std::string(argv[1]) == "--help" ? 0 : 2;
    }
    anvil::platform::useBinaryStdio();
    static anvil::lsp::Server server; // outlives the detached reader thread
    int code = server.run();
    std::fflush(stdout);
    std::_Exit(code);
}
