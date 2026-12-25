#include "session.hpp"

#include "values.hpp"

#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/lexer/lexer.hpp"
#include "anvil/loader/module_loader.hpp"
#include "anvil/mir/lower.hpp"
#include "anvil/platform/platform.hpp"
#include "anvil/sema/sema.hpp"

#include <algorithm>
#include <utility>
#include <variant>

namespace anvil::repl {

namespace {

const std::string ModuleName = "repl";
const std::string EntryName = "repl_entry";   // the function around an entry
const std::string TargetName = "repl_target"; // the variable an entry stores into

std::vector<Token> tokensOf(const std::string& text) {
    SourceManager sources;
    DiagnosticEngine ignored(sources);
    return Lexer(sources, sources.addFile("", text), ignored).lexAll();
}

int depthChange(TokenKind kind) {
    switch (kind) {
    case TokenKind::LParen:
    case TokenKind::LBracket:
    case TokenKind::LBrace:
        return 1;
    case TokenKind::RParen:
    case TokenKind::RBracket:
    case TokenKind::RBrace:
        return -1;
    default:
        return 0;
    }
}

/// Splits at the ends of statements that are not inside brackets.
std::vector<std::string> splitStatements(const std::string& text) {
    std::vector<std::string> out;
    int depth = 0;
    size_t begin = std::string::npos, end = 0;
    for (const Token& token : tokensOf(text)) {
        bool boundary = token.is(TokenKind::Terminator) || token.is(TokenKind::Eof);
        if (boundary && depth <= 0) {
            if (begin != std::string::npos)
                out.push_back(text.substr(begin, end - begin));
            begin = std::string::npos;
            continue;
        }
        depth += depthChange(token.kind);
        if (begin == std::string::npos)
            begin = token.span.begin;
        end = token.span.end;
    }
    return out;
}

// What replaces the C library's functions of the same name inside the session. Generated
// code between the entry and here has nothing to clean up, so leaving it is safe.
[[noreturn]] void hostAbort() {
    platform::leaveGuarded();
}
int hostRaise(int) {
    platform::leaveGuarded();
}
void* hostSignal(int, void*) {
    return nullptr;
} // the session has its own handlers

} // namespace

bool isIncomplete(const std::string& text) {
    int depth = 0;
    for (const Token& token : tokensOf(text))
        depth += depthChange(token.kind);
    return depth > 0;
}

/// One compilation: the session's declarations and an entry.
struct Session::Program {
    SourceManager sources;
    DiagnosticEngine diags{sources};
    std::vector<ast::SourceFile> files;
    std::vector<const ast::SourceFile*> order;
    std::vector<FileID> ids;
    sema::SemaResult sema;

    const ast::FnDecl* entry() const {
        for (const ast::Decl& decl : files[0].decls)
            if (const auto* fn = std::get_if<ast::FnDecl>(&decl.node))
                if (fn->name == EntryName)
                    return fn;
        return nullptr;
    }

    /// Diagnostics without line numbers, which would count lines the user never saw.
    Result errors() const {
        Result result{false, ""};
        for (const Diagnostic& d : diags.diagnostics()) {
            if (d.span.isValid() && d.span.file != ids[0]) {
                result.output += diags.render(d);
                continue;
            }
            result.output += "error";
            if (d.code)
                result.output += "[" + codeName(*d.code) + "]";
            std::string message = d.message;
            // Past the entry is only the '}' that this program added.
            bool pastEnd = d.span.isValid() && d.span.begin + 2 >= sources.contents(ids[0]).size();
            if (size_t at = message.find("'}'"); pastEnd && at != std::string::npos)
                message.replace(at, 3, "the end of the entry");
            result.output += ": " + message + "\n";
            if (d.span.isValid() && !pastEnd) {
                LineCol at = sources.lineCol(d.span.file, d.span.begin);
                std::string line(sources.lineText(d.span.file, at.line));
                size_t width = std::min<size_t>(d.span.length(), line.size() + 1 - at.col);
                result.output += "    " + line + "\n    " + std::string(at.col - 1, ' ') + "^" +
                                 std::string(width > 1 ? width - 1 : 0, '~') + "\n";
            }
            for (const std::string& help : d.helps)
                result.output += "  help: " + help + "\n";
        }
        return result;
    }
};

Session::Session(std::string& error) : jit_(backend::createLLVMJitSession(error)) {
    if (!jit_)
        return;
    jit_->define("abort", reinterpret_cast<void*>(&hostAbort), error) &&
        jit_->define("raise", reinterpret_cast<void*>(&hostRaise), error) &&
        jit_->define("signal", reinterpret_cast<void*>(&hostSignal), error);
}

std::string Session::sourceOf(const State& state, const std::string& entry) const {
    std::string out = "module " + ModuleName + "\n";
    for (const std::string& use : state.uses)
        out += use + "\n";
    for (const Decl& decl : state.decls)
        out += decl.text + "\n";
    for (const Var& var : state.vars)
        out += var.name + ": " + var.type + "\n";
    return out + EntryName + " :: fn() {\n" + entry + "\n}\n";
}

std::unique_ptr<Session::Program> Session::check(const State& state,
                                                 const std::string& entry) const {
    auto program = std::make_unique<Program>();
    ModuleLoader::Options options;
    options.implicitModules = {mir::RuntimeModule};
    bool first = true;
    options.overlay = [&](const std::filesystem::path&) -> std::optional<std::string> {
        if (!std::exchange(first, false))
            return std::nullopt;
        return sourceOf(state, entry);
    };
    ModuleLoader loader(program->sources, program->diags, std::move(options));
    bool loaded = loader.load(ModuleName + ".anv", program->files);
    program->ids = loader.fileIds();
    if (!loaded)
        return program;
    for (const ast::SourceFile& file : program->files)
        program->order.push_back(&file);
    program->sema = sema::Sema(program->sources, program->diags).analyzeProgram(program->order);
    return program;
}

Session::Result Session::run(const State& state, Program& program) {
    mir::LowerOptions options;
    options.checks = &program.sources;
    mir::Module module = mir::lowerProgram(program.order, program.sema, program.diags, options);
    if (program.diags.hadError())
        return program.errors();

    // Give the session's symbols names of their own, and drop what the JIT already has.
    const std::string prefix = ModuleName + ".";
    std::string entry = "entry" + std::to_string(counter_++);
    std::set<std::string> added;
    for (mir::Function& fn : module.functions) {
        if (fn.isExtern)
            continue;
        if (fn.name == prefix + EntryName)
            fn.name = entry;
        else if (fn.name == "main" || fn.name.rfind(prefix, 0) == 0)
            fn.name = ModuleName + std::to_string(state.generation) + "." + fn.symbol->name;
        if (defined_.count(fn.name)) {
            fn.isExtern = true;
            fn.blocks.clear();
        } else {
            added.insert(fn.name);
        }
    }
    for (mir::GlobalVar& global : module.globals) {
        if (global.name.rfind(prefix, 0) == 0)
            for (const Var& var : state.vars)
                if (var.name == global.symbol->name)
                    global.name = var.link;
        if (defined_.count(global.name))
            global.isExtern = true;
        else
            added.insert(global.name);
    }

    std::string error;
    // This fails most often for an 'extern fn' that no loaded library has.
    if (!jit_->add(module, error))
        return {false, "error: " + error + "\n"};
    defined_.insert(added.begin(), added.end());

    void* start = jit_->find(entry, error);
    void* top = start ? jit_->find("std.panic.top", error) : nullptr;
    void* crashed = top ? jit_->find("std.panic.on_signal", error) : nullptr;
    if (!crashed)
        return {false, "error: " + error + "\n"};
    *static_cast<void**>(top) = nullptr; // a panic leaves frames behind
    bool finished = platform::runGuarded(reinterpret_cast<void (*)()>(start),
                                         reinterpret_cast<void (*)(int)>(crashed));
    std::fflush(stdout);
    return {finished, ""};
}

std::string Session::spell(const sema::Type* type, const Program& program, Result& result) const {
    using K = sema::Type::Kind;
    switch (type->kind) {
    case K::Pointer:
        return "^" + spell(type->element, program, result);
    case K::Slice:
        if (type->element->kind == K::Prim && type->element->prim == sema::PrimKind::U8)
            return "str";
        return "[]" + spell(type->element, program, result);
    case K::Array:
        return "[" + std::to_string(type->arraySize) + "]" + spell(type->element, program, result);
    case K::Fn: {
        std::string out = "fn(";
        for (size_t i = 0; i < type->fnParams.size(); ++i)
            out += (i ? ", " : "") + spell(type->fnParams[i], program, result);
        out += ")";
        return type->fnReturn->isVoid() ? out
                                        : out + " -> " + spell(type->fnReturn, program, result);
    }
    case K::Struct:
    case K::Choice: {
        Span span = type->structDecl ? type->structDecl->nameSpan : type->choiceDecl->nameSpan;
        size_t index =
            std::find(program.ids.begin(), program.ids.end(), span.file) - program.ids.begin();
        if (index == 0)
            return type->name;
        const auto& path = program.files[index].moduleName;
        for (const ast::UseDecl& use : program.files[0].uses)
            if (use.path == path)
                return path.back() + "." + type->name;
        std::string module = joinModulePath(path);
        result = {false, "error: this has type '" + module + "." + type->name + "'; enter 'use " +
                             module + "' first\n"};
        return "";
    }
    default:
        return sema::typeToString(type);
    }
}

namespace {

bool mentionsLocalType(const sema::Type* type, FileID local) {
    if (type->structDecl)
        return type->structDecl->nameSpan.file == local;
    if (type->choiceDecl)
        return type->choiceDecl->nameSpan.file == local;
    if (type->element)
        return mentionsLocalType(type->element, local);
    return std::any_of(type->fnParams.begin(), type->fnParams.end(),
                       [&](const sema::Type* t) { return mentionsLocalType(t, local); }) ||
           (type->fnReturn && mentionsLocalType(type->fnReturn, local));
}

} // namespace

// ---------------------------------------------------------------------------
// Entries
// ---------------------------------------------------------------------------

Session::Result Session::eval(const std::string& text) {
    Result all;
    for (const std::string& statement : splitStatements(text)) {
        Result one = evalOne(statement);
        all.output += one.output;
        all.ok = one.ok;
        if (!one.ok)
            break;
    }
    return all;
}

Session::Result Session::evalOne(const std::string& text) {
    std::vector<Token> tokens = tokensOf(text);
    if (tokens[0].is(TokenKind::KwUse))
        return evalUse(text);
    if (tokens[0].is(TokenKind::Identifier) && tokens[1].is(TokenKind::ColonColon))
        return evalDecl(text.substr(0, tokens[0].span.end), text);

    std::unique_ptr<Program> program = check(state_, text);
    if (program->diags.hadError())
        return program->errors();
    const ast::FnDecl* entry = program->entry();
    if (entry->body->stmts.size() == 1) {
        const ast::Stmt& stmt = entry->body->stmts[0];
        if (std::holds_alternative<ast::VarDeclStmt>(stmt.node))
            return evalVar(text, *program);
        if (const auto* s = std::get_if<ast::ExprStmt>(&stmt.node)) {
            const sema::Type* type = program->sema.exprTypes.at(&s->expr);
            if (!type->isVoid())
                return evalExpression(text, type, *program);
        }
    }
    return run(state_, *program);
}

Session::Result Session::evalUse(const std::string& text) {
    State next = state_;
    if (std::find(next.uses.begin(), next.uses.end(), text) == next.uses.end())
        next.uses.push_back(text);
    std::unique_ptr<Program> program = check(next, "");
    if (program->diags.hadError())
        return program->errors();
    state_ = std::move(next);
    return {};
}

Session::Result Session::evalDecl(const std::string& name, const std::string& text) {
    State next = state_;
    Result result;
    auto old = std::find_if(next.decls.begin(), next.decls.end(),
                            [&](const Decl& decl) { return decl.name == name; });
    if (old == next.decls.end()) {
        next.decls.push_back({name, text});
    } else {
        old->text = text;
        ++next.generation; // functions that used the old one are compiled again
        // A variable's memory was laid out for the old declaration.
        bool isFunction = tokensOf(text)[2].is(TokenKind::KwFn);
        if (!isFunction)
            std::erase_if(next.vars, [&](const Var& var) {
                if (var.ofSessionType)
                    result.output += "'" + var.name + "' is gone, because '" + name + "' changed\n";
                return var.ofSessionType;
            });
    }
    // The name may have been a variable.
    std::erase_if(next.vars, [&](const Var& var) { return var.name == name; });

    std::unique_ptr<Program> program = check(next, "");
    if (program->diags.hadError())
        return program->errors();
    Result compiled = run(next, *program); // reports what only code generation can find
    if (!compiled.ok)
        return compiled;
    state_ = std::move(next);
    return result;
}

Session::Result Session::evalVar(const std::string& text, Program& program) {
    const auto& decl = std::get<ast::VarDeclStmt>(program.entry()->body->stmts[0].node).decl;
    const sema::Type* type = program.sema.declSymbols.at(&decl)->type;
    Result result;
    std::string spelled = spell(type, program, result);
    if (!result.ok)
        return result;

    // The initializer may use a variable that this one replaces, so the new one goes by
    // another name until it has its value.
    Var var{TargetName, spelled, "var" + std::to_string(counter_++),
            mentionsLocalType(type, program.ids[0])};
    State next = state_;
    next.vars.push_back(var);
    std::string entry;
    if (decl.init)
        entry = TargetName + " = " + std::string(program.sources.text(decl.init->span));
    std::unique_ptr<Program> assignment = check(next, entry);
    if (assignment->diags.hadError())
        return assignment->errors();
    result = run(next, *assignment);
    if (!result.ok)
        return result;

    next.vars.pop_back();
    std::erase_if(next.vars, [&](const Var& old) { return old.name == decl.name; });
    size_t declsBefore = next.decls.size();
    std::erase_if(next.decls, [&](const Decl& old) { return old.name == decl.name; });
    if (next.decls.size() != declsBefore)
        ++next.generation;
    var.name = decl.name;
    next.vars.push_back(var);
    // Replacing a function or type by a variable can break what used it.
    std::unique_ptr<Program> after = check(next, "");
    if (after->diags.hadError())
        return after->errors();
    // Functions refer to a variable by name; compile them again if it moved.
    ++next.generation;
    state_ = std::move(next);
    return result;
}

Session::Result Session::evalExpression(const std::string& text, const sema::Type* type,
                                        const Program& program) {
    Result result;
    std::string spelled = spell(type, program, result);
    if (!result.ok)
        return result;
    std::string link = "value" + std::to_string(counter_++);
    State next = state_;
    next.vars.push_back({TargetName, spelled, link, false});
    std::unique_ptr<Program> assignment = check(next, TargetName + " = " + text);
    if (assignment->diags.hadError())
        return assignment->errors();
    result = run(next, *assignment);
    if (!result.ok)
        return result;
    void* data = jit_->find(link, result.output);
    if (!data)
        return {false, "error: " + result.output + "\n"};
    result.output = formatValue(data, type) + "  # " + spelled + "\n";
    return result;
}

Session::Result Session::typeOf(const std::string& expression) {
    std::unique_ptr<Program> program = check(state_, expression);
    if (program->diags.hadError())
        return program->errors();
    const auto& stmts = program->entry()->body->stmts;
    const auto* s = stmts.size() == 1 ? std::get_if<ast::ExprStmt>(&stmts[0].node) : nullptr;
    if (!s)
        return {false, "error: ':type' needs one expression\n"};
    const sema::Type* type = program->sema.exprTypes.at(&s->expr);
    Result result;
    std::string spelled = type->isVoid() ? "nothing" : spell(type, *program, result);
    return result.ok ? Result{true, spelled + "\n"} : result;
}

std::string Session::listing() const {
    std::string out;
    for (const std::string& use : state_.uses)
        out += use + "\n";
    for (const Decl& decl : state_.decls)
        out += decl.text + "\n";
    for (const Var& var : state_.vars)
        out += var.name + ": " + var.type + "\n";
    return out;
}

} // namespace anvil::repl
