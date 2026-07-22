// anvilc — the driver: source -> tokens -> AST -> typed AST -> MIR -> object
// -> executable. Depends on the backend *interface* and its factory only; no
// LLVM type ever appears here (ARCHITECTURE.md invariant 1).
//
// Diagnostics are collected through the whole pipeline and printed exactly
// once, as human-readable text (stderr) or as JSON (stdout, for tooling such
// as the language server — D-0016).

#include "anvil/ast/print.hpp"
#include "anvil/backend/backend.hpp"
#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/mir/lower.hpp"
#include "anvil/mir/print.hpp"
#include "anvil/parser/parser.hpp"
#include "anvil/platform/platform.hpp"
#include "anvil/sema/sema.hpp"

#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace {

enum class EmitOption { Ast, Mir, LlvmIr, Assembly, Object, Executable };
enum class DiagFormat { Text, Json };

struct Options {
    std::string inputPath;
    std::string outputPath;
    std::string targetTriple;
    EmitOption emit = EmitOption::Executable;
    DiagFormat diagFormat = DiagFormat::Text;
    bool checkOnly = false;
    int optLevel = 0;
    bool keepTemps = false;
};

void printUsage() {
    std::fputs(
        "usage: anvilc [options] <input.anv>\n"
        "\n"
        "options:\n"
        "  -o <path>            write output to <path>\n"
        "  --emit=<kind>        ast | mir | llvm-ir | asm | obj | exe  (default: exe)\n"
        "  --check              parse and type-check only; no code generation\n"
        "  --diagnostics=<fmt>  text | json  (default: text; json goes to stdout)\n"
        "  --target=<triple>    target triple (default: host)\n"
        "  -O0 -O1 -O2 -O3      optimization level (default: -O0)\n"
        "  --keep-temps         keep the intermediate object file\n"
        "  --version            print version information\n"
        "  -h, --help           print this help\n",
        stdout);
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
        if (startsWith(arg, "--emit=")) {
            std::string kind = arg.substr(7);
            if (kind == "ast")
                options.emit = EmitOption::Ast;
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
    case EmitOption::Ast:
    case EmitOption::Mir:
    case EmitOption::LlvmIr:
        return {}; // textual dumps go to stdout unless -o is given
    case EmitOption::Assembly:
        return input.replace_extension(".s").string();
    case EmitOption::Object:
        return input.replace_extension(".o").string();
    case EmitOption::Executable:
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

/// {"version":1,"diagnostics":[{severity,message[,file,line,col,endLine,endCol]}]}
/// Lines/columns are 1-based; end is exclusive. Span-less diagnostics (e.g.
/// "cannot open file") omit the position fields.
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
        out += "\",\"message\":\"" + jsonEscape(d.message) + "\"";
        if (d.span.isValid()) {
            anvil::LineCol begin = sources.lineCol(d.span.file, d.span.begin);
            anvil::LineCol end = sources.lineCol(d.span.file, d.span.end);
            out += ",\"file\":\"" + jsonEscape(sources.fileName(d.span.file)) + "\"";
            out += ",\"line\":" + std::to_string(begin.line);
            out += ",\"col\":" + std::to_string(begin.col);
            out += ",\"endLine\":" + std::to_string(end.line);
            out += ",\"endCol\":" + std::to_string(end.col);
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
    std::fwrite(text.data(), 1, text.size(), stderr);
}

/// Links one object into an executable by shelling out to a C toolchain driver
/// (charter §5: start with the system linker). Failures are reported through
/// `diags` so they reach JSON consumers too.
bool link(const std::string& objectPath, const std::string& outputPath,
          const std::string& targetTriple, anvil::DiagnosticEngine& diags) {
    std::string driver = anvil::platform::findLinkerDriver();
    if (driver.empty()) {
        diags.error({}, "no C toolchain driver found for linking; set ANVIL_CC or put "
                        "clang/gcc/cc on PATH");
        return false;
    }

    std::vector<std::string> args{objectPath, "-o", outputPath};
    if (!targetTriple.empty())
        args.push_back("--target=" + targetTriple);

    anvil::platform::ProcessResult result = anvil::platform::runProcess(driver, args);
    if (!result.launched) {
        diags.error({}, "could not run the linker '" + driver + "'");
        return false;
    }
    if (result.exitCode != 0) {
        std::fwrite(result.output.data(), 1, result.output.size(), stderr);
        diags.error({}, "linking failed (" + driver + " exited with " +
                            std::to_string(result.exitCode) + ")");
        return false;
    }
    return true;
}

/// The pipeline. Reports everything through `diags`; the caller prints once.
int compile(const Options& options, anvil::SourceManager& sources,
            anvil::DiagnosticEngine& diags) {
    auto fileId = sources.addFileFromDisk(options.inputPath);
    if (!fileId) {
        diags.error({}, "cannot open '" + options.inputPath + "'");
        return 1;
    }

    anvil::Parser parser(sources, *fileId, diags);
    anvil::ast::SourceFile unit = parser.parseFile();
    if (diags.hadError())
        return 1;

    if (!options.checkOnly && options.emit == EmitOption::Ast) {
        std::string path =
            options.outputPath.empty() ? defaultOutputPath(options) : options.outputPath;
        return writeTextOutput(anvil::ast::print(unit) + "\n", path) ? 0 : 1;
    }

    anvil::sema::Sema sema(sources, diags);
    anvil::sema::SemaResult checked = sema.analyze(unit);
    if (diags.hadError())
        return 1;

    if (options.checkOnly)
        return 0;

    anvil::mir::Module module = anvil::mir::lower(unit, checked, diags);
    if (diags.hadError())
        return 1;

    if (options.emit == EmitOption::Mir) {
        std::string path =
            options.outputPath.empty() ? defaultOutputPath(options) : options.outputPath;
        return writeTextOutput(anvil::mir::print(module), path) ? 0 : 1;
    }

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
        diags.error({}, error);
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
        bool linked = link(objectPath, outputPath, options.targetTriple, diags);
        if (!options.keepTemps) {
            std::error_code ec;
            std::filesystem::remove(objectPath, ec);
        }
        if (!linked)
            return 1;
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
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
