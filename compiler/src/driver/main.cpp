// anvilc — the driver: source -> tokens -> AST -> typed AST -> MIR -> object
// -> executable. Depends on the backend *interface* and its factory only; no
// LLVM type ever appears here (ARCHITECTURE.md invariant 1).
//
// Diagnostics are collected through the whole pipeline and printed exactly
// once, as human-readable text (stderr) or as JSON (stdout, for tooling such
// as the language server — D-0016).

#include "anvil/ast/print.hpp"
#include "anvil/backend/backend.hpp"
#include "anvil/mir/parse.hpp"
#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/lexer/lexer.hpp"
#include "anvil/mir/lower.hpp"
#include "anvil/mir/print.hpp"
#include "anvil/parser/parser.hpp"
#include "anvil/platform/platform.hpp"
#include "anvil/sema/sema.hpp"

#include <cstdio>
#include <sstream>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace {

enum class EmitOption { Tokens, Ast, Types, Mir, LlvmIr, Assembly, Object, Executable };
enum class DiagFormat { Text, Json };

struct Options {
    std::string inputPath;
    std::string outputPath;
    std::string targetTriple;
    std::vector<std::string> linkArgs; // -Xlink passthrough, in order
    EmitOption emit = EmitOption::Executable;
    DiagFormat diagFormat = DiagFormat::Text;
    bool checkOnly = false;
    int optLevel = 0;
    bool keepTemps = false;
    bool fromMir = false; // input is MIR text, not Anvil source
};

void printUsage() {
    std::fputs("usage: anvilc [options] <input.anv>\n"
               "       anvilc explain [<code>]    explain an error code, or list them all\n"
               "\n"
               "options:\n"
               "  -o <path>            write output to <path>\n"
               "  --emit=<kind>        tokens | ast | types | mir | llvm-ir | asm | obj | exe\n"
               "                       (default: exe)\n"
               "  --check              parse and type-check only; no code generation\n"
               "  --from-mir           input is MIR text (as --emit=mir writes it), not\n"
               "                       Anvil source; skips the front end entirely\n"
               "  --diagnostics=<fmt>  text | json  (default: text; json goes to stdout)\n"
               "  --target=<triple>    target triple (default: host)\n"
               "  --print-targets      list the target architectures this build supports\n"
               "  -Xlink <arg>         pass <arg> straight to the linker (repeatable)\n"
               "  -O0 -O1 -O2 -O3      optimization level (default: -O0)\n"
               "  --keep-temps         keep the intermediate object file\n"
               "  --version            print version information\n"
               "  -h, --help           print this help\n",
               stdout);
}

/// wasm targets are freestanding here: no libc, no C runtime, and `extern`
/// declarations become imports the embedder supplies (D-0019).
bool isWasmTarget(const std::string& triple) {
    return triple.rfind("wasm32", 0) == 0 || triple.rfind("wasm64", 0) == 0;
}

bool startsWith(const std::string& text, const char* prefix) {
    return text.rfind(prefix, 0) == 0;
}

/// Returns false when parsing fails; `wantsExit` marks --help/--version.
bool parseArgs(int argc, char** argv, Options& options, bool& wantsExit) {
    wantsExit = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            printUsage();
            wantsExit = true;
            return true;
        }
        if (arg == "--version") {
            auto backend = anvil::backend::createLLVMBackend();
            std::printf("anvilc 0.1.0-dev (%s, host %s)\n", backend->name().c_str(),
                        backend->hostTriple().c_str());
            wantsExit = true;
            return true;
        }
        if (arg == "-o") {
            if (i + 1 >= argc) {
                std::fputs("anvilc: error: -o requires a path\n", stderr);
                return false;
            }
            options.outputPath = argv[++i];
            continue;
        }
        if (arg == "--keep-temps") {
            options.keepTemps = true;
            continue;
        }
        if (arg == "--print-targets") {
            auto backend = anvil::backend::createLLVMBackend();
            for (const std::string& target : backend->supportedTargets())
                std::printf("%s\n", target.c_str());
            wantsExit = true;
            return true;
        }
        if (arg == "-Xlink") {
            if (i + 1 >= argc) {
                std::fputs("anvilc: error: -Xlink requires an argument\n", stderr);
                return false;
            }
            options.linkArgs.push_back(argv[++i]);
            continue;
        }
        if (arg == "--check") {
            options.checkOnly = true;
            continue;
        }
        if (startsWith(arg, "--diagnostics=")) {
            std::string format = arg.substr(14);
            if (format == "text")
                options.diagFormat = DiagFormat::Text;
            else if (format == "json")
                options.diagFormat = DiagFormat::Json;
            else {
                std::fprintf(stderr, "anvilc: error: unknown diagnostics format '%s'\n",
                             format.c_str());
                return false;
            }
            continue;
        }
        if (arg == "--from-mir") {
            options.fromMir = true;
            continue;
        }
        if (startsWith(arg, "--emit=")) {
            std::string kind = arg.substr(7);
            if (kind == "tokens")
                options.emit = EmitOption::Tokens;
            else if (kind == "ast")
                options.emit = EmitOption::Ast;
            else if (kind == "types")
                options.emit = EmitOption::Types;
            else if (kind == "mir")
                options.emit = EmitOption::Mir;
            else if (kind == "llvm-ir")
                options.emit = EmitOption::LlvmIr;
            else if (kind == "asm")
                options.emit = EmitOption::Assembly;
            else if (kind == "obj")
                options.emit = EmitOption::Object;
            else if (kind == "exe")
                options.emit = EmitOption::Executable;
            else {
                std::fprintf(stderr, "anvilc: error: unknown --emit kind '%s'\n", kind.c_str());
                return false;
            }
            continue;
        }
        if (startsWith(arg, "--target=")) {
            options.targetTriple = arg.substr(9);
            continue;
        }
        if (arg.size() == 3 && startsWith(arg, "-O") && arg[2] >= '0' && arg[2] <= '3') {
            options.optLevel = arg[2] - '0';
            continue;
        }
        if (!arg.empty() && arg[0] == '-') {
            std::fprintf(stderr, "anvilc: error: unknown option '%s'\n", arg.c_str());
            return false;
        }
        if (!options.inputPath.empty()) {
            std::fputs("anvilc: error: only one input file is supported\n", stderr);
            return false;
        }
        options.inputPath = arg;
    }

    if (options.inputPath.empty()) {
        std::fputs("anvilc: error: no input file\n", stderr);
        printUsage();
        return false;
    }
    return true;
}

std::string defaultOutputPath(const Options& options) {
    std::filesystem::path input(options.inputPath);
    switch (options.emit) {
    case EmitOption::Tokens:
    case EmitOption::Ast:
    case EmitOption::Types:
    case EmitOption::Mir:
    case EmitOption::LlvmIr:
        return {}; // textual dumps go to stdout unless -o is given
    case EmitOption::Assembly:
        return input.replace_extension(".s").string();
    case EmitOption::Object:
        return input.replace_extension(".o").string();
    case EmitOption::Executable:
        // A wasm "executable" is a module for an embedder, not a host binary.
        if (isWasmTarget(options.targetTriple))
            return input.replace_extension(".wasm").string();
        return input.replace_extension(anvil::platform::executableSuffix()).string();
    }
    return {};
}

bool writeTextOutput(const std::string& text, const std::string& path) {
    if (path.empty()) {
        std::fwrite(text.data(), 1, text.size(), stdout);
        return true;
    }
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
        std::fprintf(stderr, "anvilc: error: cannot write '%s'\n", path.c_str());
        return false;
    }
    std::fwrite(text.data(), 1, text.size(), file);
    std::fclose(file);
    return true;
}

std::string jsonEscape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (unsigned char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04X", c);
                out += buf;
            } else {
                out += static_cast<char>(c); // UTF-8 passes through
            }
        }
    }
    return out;
}

/// Serializes one span's position fields (1-based lines/columns, exclusive
/// end). Emits nothing for span-less entries, so consumers can test for
/// "line" to decide whether a location is available.
void appendPosition(std::string& out, const anvil::SourceManager& sources, anvil::Span span) {
    if (!span.isValid())
        return;
    anvil::LineCol begin = sources.lineCol(span.file, span.begin);
    anvil::LineCol end = sources.lineCol(span.file, span.end);
    out += ",\"file\":\"" + jsonEscape(sources.fileName(span.file)) + "\"";
    out += ",\"line\":" + std::to_string(begin.line);
    out += ",\"col\":" + std::to_string(begin.col);
    out += ",\"endLine\":" + std::to_string(end.line);
    out += ",\"endCol\":" + std::to_string(end.col);
}

/// {"version":1,"diagnostics":[{severity[,code],message[,position]
///                              [,notes:[...]][,help:[...]]}]}
/// Every error has a code. Notes are secondary locations ("previous declaration
/// here") and carry the same position fields; help entries are plain strings.
std::string diagnosticsToJson(const anvil::DiagnosticEngine& diags,
                              const anvil::SourceManager& sources) {
    std::string out = "{\"version\":1,\"diagnostics\":[";
    bool first = true;
    for (const anvil::Diagnostic& d : diags.diagnostics()) {
        if (!first)
            out += ",";
        first = false;
        out += "{\"severity\":\"";
        out += anvil::severityName(d.severity);
        out += "\"";
        if (d.code)
            out += ",\"code\":\"" + anvil::codeName(*d.code) + "\"";
        out += ",\"message\":\"" + jsonEscape(d.message) + "\"";
        appendPosition(out, sources, d.span);
        if (!d.notes.empty()) {
            out += ",\"notes\":[";
            bool firstNote = true;
            for (const anvil::Note& note : d.notes) {
                if (!firstNote)
                    out += ",";
                firstNote = false;
                out += "{\"message\":\"" + jsonEscape(note.message) + "\"";
                appendPosition(out, sources, note.span);
                out += "}";
            }
            out += "]";
        }
        if (!d.helps.empty()) {
            out += ",\"help\":[";
            for (size_t i = 0; i < d.helps.size(); ++i) {
                out += i == 0 ? "\"" : ",\"";
                out += jsonEscape(d.helps[i]) + "\"";
            }
            out += "]";
        }
        out += "}";
    }
    out += "]}\n";
    return out;
}

void printDiagnostics(const Options& options, const anvil::DiagnosticEngine& diags,
                      const anvil::SourceManager& sources) {
    if (options.diagFormat == DiagFormat::Json) {
        std::string json = diagnosticsToJson(diags, sources);
        std::fwrite(json.data(), 1, json.size(), stdout);
        return;
    }
    std::string text = diags.renderAll();
    for (const anvil::Diagnostic& d : diags.diagnostics()) {
        if (d.code) {
            text += "For more about an error, run 'anvilc explain <code>', for example 'anvilc "
                    "explain " +
                    anvil::codeName(*d.code) + "'.\n";
            break;
        }
    }
    std::fwrite(text.data(), 1, text.size(), stderr);
}

/// Links one object into the final artifact. Native targets go through a C
/// toolchain driver, which knows where the platform's CRT and default
/// libraries live (D-0015); wasm targets are linked directly with wasm-ld
/// because they are freestanding and need no C runtime at all (D-0019).
/// Failures are reported through `diags` so they reach JSON consumers too.
bool link(const std::string& objectPath, const std::string& outputPath,
          const Options& options, anvil::DiagnosticEngine& diags) {
    std::string linker;
    std::vector<std::string> args;

    if (isWasmTarget(options.targetTriple)) {
        linker = anvil::platform::findTool("wasm-ld", "ANVIL_WASM_LD");
        if (linker.empty()) {
            diags.error(anvil::DiagCode::LinkerUnavailable, {},
                        "no 'wasm-ld' found for linking wasm targets; set ANVIL_WASM_LD "
                        "or put wasm-ld on PATH");
            return false;
        }
        args = {objectPath, "-o", outputPath,
                // No _start: the embedder calls an export directly.
                "--no-entry",
                // Let the embedder call main().
                "--export=main",
                // extern declarations become imports the embedder supplies.
                "--allow-undefined"};
    } else {
        linker = anvil::platform::findLinkerDriver();
        if (linker.empty()) {
            diags.error(anvil::DiagCode::LinkerUnavailable, {},
                        "no C toolchain driver found for linking; set ANVIL_CC or put "
                        "clang/gcc/cc on PATH");
            return false;
        }
        args = {objectPath, "-o", outputPath};
        if (!options.targetTriple.empty())
            args.push_back("--target=" + options.targetTriple);
    }

    for (const std::string& extra : options.linkArgs)
        args.push_back(extra);

    anvil::platform::ProcessResult result = anvil::platform::runProcess(linker, args);
    if (!result.launched) {
        diags.error(anvil::DiagCode::LinkerUnavailable, {},
                    "could not run the linker '" + linker + "'");
        return false;
    }
    if (result.exitCode != 0) {
        std::fwrite(result.output.data(), 1, result.output.size(), stderr);
        diags.error(anvil::DiagCode::LinkFailed, {},
                    "linking failed (" + linker + " exited with " +
                        std::to_string(result.exitCode) + ")");
        return false;
    }
    return true;
}

std::string joinModulePath(const std::vector<std::string>& parts) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0)
            out += ".";
        out += parts[i];
    }
    return out;
}

/// Loads the root file plus every transitively `use`d module (D-0018).
/// `use a.b` maps to a/b.anv, searched in the importing file's directory,
/// each ANVIL_PATH entry, then the stdlib next to the compiler. Whole-program:
/// the result is one vector of parsed files, root first.
class ModuleLoader {
public:
    ModuleLoader(anvil::SourceManager& sources, anvil::DiagnosticEngine& diags)
        : sources_(sources), diags_(diags) {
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
        std::filesystem::path exe = anvil::platform::executablePath();
        if (!exe.empty()) {
            // Build layout (build/compiler/anvilc -> repo/stdlib), then a
            // conventional installed layout (anvilc next to stdlib/).
            stdlibDirs_.push_back(exe.parent_path() / ".." / ".." / "stdlib");
            stdlibDirs_.push_back(exe.parent_path() / "stdlib");
        }
    }

    bool load(const std::string& rootPath, std::vector<anvil::ast::SourceFile>& out) {
        auto rootUnit = parseFile(rootPath);
        if (!rootUnit)
            return false;
        rootDir_ = std::filesystem::path(rootPath).parent_path();
        std::string rootName = joinModulePath(rootUnit->moduleName);
        if (!rootName.empty())
            state_[rootName] = State::Loaded;
        out.push_back(std::move(*rootUnit));
        // Breadth of the import graph, depth-first for cycle detection.
        if (!loadImports(out[0], rootDir_, out))
            return false;
        return !diags_.hadError();
    }

private:
    enum class State { Loading, Loaded };

    std::optional<anvil::ast::SourceFile> parseFile(const std::string& path) {
        auto fileId = sources_.addFileFromDisk(path);
        if (!fileId) {
            diags_.error(anvil::DiagCode::CannotOpenFile, {}, "cannot open '" + path + "'");
            return std::nullopt;
        }
        anvil::Parser parser(sources_, *fileId, diags_);
        return parser.parseFile();
    }

    bool loadImports(const anvil::ast::SourceFile& unit,
                     const std::filesystem::path& unitDir,
                     std::vector<anvil::ast::SourceFile>& out) {
        for (const anvil::ast::UseDecl& use : unit.uses) {
            std::string name = joinModulePath(use.path);
            auto it = state_.find(name);
            if (it != state_.end()) {
                if (it->second == State::Loading)
                    diags_.error(anvil::DiagCode::CyclicImport, use.span,
                                 "cyclic import of module '" + name + "'");
                continue;
            }

            std::filesystem::path relative;
            for (const std::string& part : use.path)
                relative /= part;
            relative += ".anv";

            std::filesystem::path found;
            std::vector<std::filesystem::path> candidates{unitDir, rootDir_};
            candidates.insert(candidates.end(), envDirs_.begin(), envDirs_.end());
            candidates.insert(candidates.end(), stdlibDirs_.begin(), stdlibDirs_.end());
            for (const std::filesystem::path& dir : candidates) {
                std::error_code ec;
                std::filesystem::path candidate = dir / relative;
                if (std::filesystem::exists(candidate, ec)) {
                    found = candidate;
                    break;
                }
            }
            if (found.empty()) {
                diags_.error(anvil::DiagCode::ModuleNotFound, use.span,
                             "cannot find module '" + name + "' (looked for " +
                                 relative.generic_string() +
                                 " next to the importing file, in ANVIL_PATH, and "
                                 "in the stdlib)");
                continue;
            }

            state_[name] = State::Loading;
            auto imported = parseFile(found.string());
            if (!imported)
                continue;
            if (joinModulePath(imported->moduleName) != name) {
                diags_.error(anvil::DiagCode::ModuleNameMismatch, use.span,
                             "file '" + found.generic_string() + "' declares module '" +
                                 joinModulePath(imported->moduleName) + "', expected '" + name +
                                 "'");
            }
            anvil::ast::SourceFile moved = std::move(*imported);
            std::filesystem::path importedDir = found.parent_path();
            out.push_back(std::move(moved));
            // Recurse on the just-added file (index stays valid: we only append).
            size_t index = out.size() - 1;
            if (!loadImports(out[index], importedDir, out))
                return false;
            state_[name] = State::Loaded;
        }
        return true;
    }

    anvil::SourceManager& sources_;
    anvil::DiagnosticEngine& diags_;
    std::filesystem::path rootDir_;
    std::vector<std::filesystem::path> envDirs_;
    std::vector<std::filesystem::path> stdlibDirs_;
    std::unordered_map<std::string, State> state_;
};

/// Escapes a string literal's resolved value for the token dump. Both the
/// Stage 0 lexer and the self-hosted one must produce this byte for byte.
std::string escapeTokenText(const std::string& value) {
    std::string out;
    for (unsigned char c : value) {
        switch (c) {
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        case '\r': out += "\\r"; break;
        case '\0': out += "\\0"; break;
        case '\\': out += "\\\\"; break;
        case '"': out += "\\\""; break;
        default:
            if (c < 0x20 || c >= 0x7F) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\x%02X", c);
                out += buf;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    return out;
}

/// One token per line: `<Kind> <begin>-<end>[ <payload>]`, where the payload is
/// the decimal value for integer and character literals and the escaped text
/// for string literals. Float values are deliberately omitted: formatting them
/// identically in two implementations would test printf, not lexing.
std::string tokensToText(const anvil::SourceManager& sources, anvil::FileID file,
                         anvil::DiagnosticEngine& diags) {
    anvil::Lexer lexer(sources, file, diags);
    std::string out;
    for (const anvil::Token& token : lexer.lexAll()) {
        std::ostringstream line;
        line << token.kind;
        out += line.str();
        out += " " + std::to_string(token.span.begin) + "-" + std::to_string(token.span.end);
        switch (token.kind) {
        case anvil::TokenKind::IntLit:
        case anvil::TokenKind::CharLit:
            out += " " + std::to_string(token.intValue);
            break;
        case anvil::TokenKind::StringLit:
            out += " \"" + escapeTokenText(token.stringValue) + "\"";
            break;
        default:
            break;
        }
        out += "\n";
    }
    return out;
}

/// Emits one line per resolved type, in a fixed pre-order walk:
///
///   D <name> <type>          a declaration's resolved type
///   F <name> <type>          a struct field or choice payload field
///   C <name>                 a choice case
///   V <name> <type>          a local, parameter, loop variable or binder
///   E <begin>-<end> <type>   an expression's type
///
/// Type expressions are deliberately not walked: sema folds an array size
/// rather than type-checking it, so those nodes carry no type on either side.
class TypeDumper {
public:
    TypeDumper(const anvil::sema::SemaResult& sema, std::string& out)
        : sema_(sema), out_(out) {}

    void file(const anvil::ast::SourceFile& unit) {
        for (const anvil::ast::Decl& decl : unit.decls)
            this->decl(decl);
    }

private:
    const anvil::sema::SemaResult& sema_;
    std::string& out_;

    template <class... Ts> struct Overloaded : Ts... {
        using Ts::operator()...;
    };
    template <class... Ts> Overloaded(Ts...) -> Overloaded<Ts...>;

    std::string typeOf(const anvil::sema::Type* type) {
        return type ? anvil::sema::typeToString(type) : std::string("?");
    }

    const anvil::sema::Type* declType(const void* node) {
        auto it = sema_.declSymbols.find(node);
        return it == sema_.declSymbols.end() ? nullptr : it->second->type;
    }

    void line(const char* tag, const std::string& name, const std::string& type) {
        out_ += tag;
        out_ += " " + name + " " + type + "\n";
    }

    void decl(const anvil::ast::Decl& d) {
        std::visit(
            Overloaded{
                [&](const anvil::ast::FnDecl& fn) {
                    line("D", fn.name, typeOf(declType(&fn)));
                    // Parameters only get symbols for functions with a body:
                    // sema never opens a scope for an extern declaration.
                    if (fn.body) {
                        for (const anvil::ast::Param& param : fn.params)
                            line("V", param.name, typeOf(declType(&param)));
                        block(*fn.body);
                    }
                },
                [&](const anvil::ast::StructDecl& s) {
                    const anvil::sema::Type* type = nullptr;
                    for (const auto& symbol : sema_.symbols) {
                        if (symbol->kind == anvil::sema::Symbol::Kind::TypeName &&
                            symbol->name == s.name)
                            type = symbol->type;
                    }
                    line("D", s.name, typeOf(type));
                    if (type) {
                        for (const auto& field : type->fields)
                            line("F", field.name, typeOf(field.type));
                    }
                },
                [&](const anvil::ast::ChoiceDecl& c) {
                    const anvil::sema::Type* type = nullptr;
                    for (const auto& symbol : sema_.symbols) {
                        if (symbol->kind == anvil::sema::Symbol::Kind::TypeName &&
                            symbol->name == c.name)
                            type = symbol->type;
                    }
                    line("D", c.name, typeOf(type));
                    if (type) {
                        for (const auto& one : type->cases) {
                            out_ += "C " + one.name + "\n";
                            for (const auto& field : one.fields)
                                line("F", field.name, typeOf(field.type));
                        }
                    }
                },
                [&](const anvil::ast::ConstDecl& c) {
                    line("D", c.name, typeOf(declType(&c)));
                    expr(c.value);
                },
                [&](const anvil::ast::GlobalDecl& g) {
                    line("D", g.decl.name, typeOf(declType(&g.decl)));
                    if (g.decl.init)
                        expr(*g.decl.init);
                },
            },
            d.node);
    }

    void block(const anvil::ast::Block& b) {
        for (const anvil::ast::Stmt& s : b.stmts)
            stmt(s);
    }

    void ifStmt(const anvil::ast::IfStmt& s) {
        expr(s.cond);
        block(s.thenBlock);
        if (s.elseBranch) {
            std::visit(Overloaded{
                           [&](const anvil::ast::Block& b) { block(b); },
                           [&](const std::unique_ptr<anvil::ast::IfStmt>& elif) {
                               ifStmt(*elif);
                           },
                       },
                       *s.elseBranch);
        }
    }

    void stmt(const anvil::ast::Stmt& s) {
        std::visit(
            Overloaded{
                [&](const anvil::ast::ExprStmt& e) { expr(e.expr); },
                [&](const anvil::ast::VarDeclStmt& v) {
                    line("V", v.decl.name, typeOf(declType(&v.decl)));
                    if (v.decl.init)
                        expr(*v.decl.init);
                },
                [&](const anvil::ast::AssignStmt& a) {
                    expr(a.target);
                    expr(a.value);
                },
                [&](const anvil::ast::ReturnStmt& r) {
                    if (r.value)
                        expr(*r.value);
                },
                [&](const anvil::ast::IfStmt& i) { ifStmt(i); },
                [&](const anvil::ast::WhileStmt& w) {
                    expr(w.cond);
                    block(w.body);
                },
                [&](const anvil::ast::ForStmt& f) {
                    line("V", f.var, typeOf(declType(&s.node)));
                    expr(f.rangeBegin);
                    expr(f.rangeEnd);
                    block(f.body);
                },
                [&](const anvil::ast::BreakStmt&) {},
                [&](const anvil::ast::ContinueStmt&) {},
                [&](const anvil::ast::MatchStmt& m) {
                    expr(m.scrutinee);
                    for (const anvil::ast::MatchArm& arm : m.arms) {
                        if (const auto* pattern =
                                std::get_if<anvil::ast::CasePattern>(&arm.pattern.node)) {
                            auto binders = sema_.patternBinders.find(pattern);
                            if (binders != sema_.patternBinders.end()) {
                                for (const anvil::sema::Symbol* binder : binders->second)
                                    line("V", binder->name, typeOf(binder->type));
                            }
                        }
                        block(arm.body);
                    }
                },
            },
            s.node);
    }

    void expr(const anvil::ast::Expr& e) {
        auto found = sema_.exprTypes.find(&e);
        out_ += "E " + std::to_string(e.span.begin) + "-" + std::to_string(e.span.end) + " " +
                typeOf(found == sema_.exprTypes.end() ? nullptr : found->second) + "\n";

        std::visit(
            Overloaded{
                [&](const anvil::ast::UnaryExpr& u) { expr(*u.operand); },
                [&](const anvil::ast::BinaryExpr& b) {
                    expr(*b.lhs);
                    expr(*b.rhs);
                },
                [&](const anvil::ast::CallExpr& c) {
                    expr(*c.callee);
                    for (const anvil::ast::Expr& arg : c.args)
                        expr(arg);
                },
                [&](const anvil::ast::IndexExpr& i) {
                    expr(*i.base);
                    expr(*i.index);
                },
                [&](const anvil::ast::FieldExpr& f) { expr(*f.base); },
                [&](const anvil::ast::DerefExpr& d) { expr(*d.operand); },
                [&](const anvil::ast::CastExpr& c) { expr(*c.value); },
                [&](const anvil::ast::StructLitExpr& s) {
                    for (const anvil::ast::StructLitField& field : s.fields)
                        expr(*field.value);
                },
                [&](const auto&) {},
            },
            e.node);
    }
};

/// The pipeline. Reports everything through `diags`; the caller prints once.
int emitModule(const anvil::mir::Module& module, const Options& options,
               anvil::DiagnosticEngine& diags);

int compile(const Options& options, anvil::SourceManager& sources,
            anvil::DiagnosticEngine& diags) {
    if (options.fromMir) {
        auto fileId = sources.addFileFromDisk(options.inputPath);
        if (!fileId) {
            diags.error(anvil::DiagCode::CannotOpenFile, {},
                        "cannot open '" + options.inputPath + "'");
            return 1;
        }
        // The parsed module owns the types and symbols it refers to, so it has
        // to outlive the backend call.
        anvil::mir::ParsedModule parsed;
        if (!anvil::mir::parse(*fileId, sources, parsed, diags))
            return 1;
        if (options.emit == EmitOption::Mir) {
            // Reprinting is how the round-trip is checked: whatever the printer
            // writes, the reader must accept and reproduce.
            std::string path =
                options.outputPath.empty() ? defaultOutputPath(options) : options.outputPath;
            return writeTextOutput(anvil::mir::print(parsed.module), path) ? 0 : 1;
        }
        if (options.checkOnly)
            return 0;
        return emitModule(parsed.module, options, diags);
    }

    if (options.emit == EmitOption::Tokens && !options.checkOnly) {
        auto fileId = sources.addFileFromDisk(options.inputPath);
        if (!fileId) {
            diags.error(anvil::DiagCode::CannotOpenFile, {},
                        "cannot open '" + options.inputPath + "'");
            return 1;
        }
        std::string path =
            options.outputPath.empty() ? defaultOutputPath(options) : options.outputPath;
        return writeTextOutput(tokensToText(sources, *fileId, diags), path) ? 0 : 1;
    }

    std::vector<anvil::ast::SourceFile> files;
    ModuleLoader loader(sources, diags);
    if (!loader.load(options.inputPath, files) || diags.hadError())
        return 1;

    std::vector<const anvil::ast::SourceFile*> filePtrs;
    for (const anvil::ast::SourceFile& file : files)
        filePtrs.push_back(&file);

    if (!options.checkOnly && options.emit == EmitOption::Ast) {
        std::string text;
        for (const anvil::ast::SourceFile& file : files)
            text += anvil::ast::print(file) + "\n";
        std::string path =
            options.outputPath.empty() ? defaultOutputPath(options) : options.outputPath;
        return writeTextOutput(text, path) ? 0 : 1;
    }

    anvil::sema::Sema sema(sources, diags);
    anvil::sema::SemaResult checked = sema.analyzeProgram(filePtrs);
    if (diags.hadError())
        return 1;

    if (options.emit == EmitOption::Types) {
        std::string text;
        TypeDumper dumper(checked, text);
        dumper.file(files[0]);
        std::string path =
            options.outputPath.empty() ? defaultOutputPath(options) : options.outputPath;
        return writeTextOutput(text, path) ? 0 : 1;
    }

    if (options.checkOnly)
        return 0;

    anvil::mir::Module module = anvil::mir::lowerProgram(filePtrs, checked, diags);
    if (diags.hadError())
        return 1;

    if (options.emit == EmitOption::Mir) {
        std::string path =
            options.outputPath.empty() ? defaultOutputPath(options) : options.outputPath;
        return writeTextOutput(anvil::mir::print(module), path) ? 0 : 1;
    }

    return emitModule(module, options, diags);
}

/// Hands a module to the backend and, for an executable, links the result.
/// Shared by the normal pipeline and `--from-mir`, which is the point: a module
/// read from text takes exactly the same path as one the front end lowered.
int emitModule(const anvil::mir::Module& module, const Options& options,
               anvil::DiagnosticEngine& diags) {
    auto backend = anvil::backend::createLLVMBackend();
    anvil::backend::TargetOptions targetOptions;
    targetOptions.targetTriple = options.targetTriple;
    targetOptions.optLevel = options.optLevel;

    std::string outputPath =
        options.outputPath.empty() ? defaultOutputPath(options) : options.outputPath;

    anvil::backend::EmitKind emitKind = anvil::backend::EmitKind::Object;
    if (options.emit == EmitOption::LlvmIr)
        emitKind = anvil::backend::EmitKind::IR;
    else if (options.emit == EmitOption::Assembly)
        emitKind = anvil::backend::EmitKind::Assembly;

    // For an executable, the object is a temporary next to the output.
    std::string objectPath = outputPath;
    bool needsLink = options.emit == EmitOption::Executable;
    if (needsLink)
        objectPath = std::filesystem::path(outputPath).replace_extension(".o").string();

    std::string emitTarget = needsLink ? objectPath : outputPath;
    if (options.emit == EmitOption::LlvmIr && emitTarget.empty()) {
        // --emit=llvm-ir with no -o still needs a file; use a sibling .ll then
        // stream it to stdout.
        emitTarget = std::filesystem::path(options.inputPath).replace_extension(".ll").string();
    }

    std::string error;
    if (!backend->emit(module, targetOptions, emitKind, emitTarget, error)) {
        diags.error(anvil::DiagCode::BackendFailed, {}, error);
        return 1;
    }

    if (options.emit == EmitOption::LlvmIr && options.outputPath.empty()) {
        std::FILE* file = std::fopen(emitTarget.c_str(), "rb");
        if (file) {
            char buffer[4096];
            size_t read = 0;
            while ((read = std::fread(buffer, 1, sizeof buffer, file)) > 0)
                std::fwrite(buffer, 1, read, stdout);
            std::fclose(file);
        }
        std::error_code ec;
        std::filesystem::remove(emitTarget, ec);
        return 0;
    }

    if (needsLink) {
        bool linked = link(objectPath, outputPath, options, diags);
        if (!options.keepTemps) {
            std::error_code ec;
            std::filesystem::remove(objectPath, ec);
        }
        if (!linked)
            return 1;
    }
    return 0;
}

/// `anvilc explain [<code>]`. Without a code, lists every code and its title.
int explain(int argc, char** argv) {
    if (argc > 3) {
        std::fputs("anvilc: error: 'explain' takes one error code\n", stderr);
        return 2;
    }
    std::string text;
    if (argc == 2) {
        for (const anvil::DiagInfo& info : anvil::allDiagInfos())
            text += anvil::codeName(info.code) + "  " + std::string(info.title) + "\n";
    } else if (const anvil::DiagInfo* info = anvil::findDiagInfo(argv[2])) {
        text = anvil::explainText(*info);
    } else {
        std::fprintf(stderr,
                     "anvilc: error: unknown error code '%s'; run 'anvilc explain' to list them\n",
                     argv[2]);
        return 2;
    }
    std::fwrite(text.data(), 1, text.size(), stdout);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 2 && std::string(argv[1]) == "explain")
        return explain(argc, argv);

    Options options;
    bool wantsExit = false;
    if (!parseArgs(argc, argv, options, wantsExit))
        return 2;
    if (wantsExit)
        return 0;

    anvil::SourceManager sources;
    anvil::DiagnosticEngine diags(sources);

    int code = compile(options, sources, diags);
    printDiagnostics(options, diags, sources);
    return diags.hadError() ? (code == 0 ? 1 : code) : code;
}
