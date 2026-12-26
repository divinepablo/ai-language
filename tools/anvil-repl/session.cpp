#include "session.hpp"

#include "values.hpp"

#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/mir/parse.hpp"
#include "anvil/platform/platform.hpp"

#include <algorithm>
#include <cstdio>
#include <optional>
#include <utility>

namespace anvil::repl {

using tool::Json;
using tool::Range;
using tool::Token;

namespace {

const std::string ModuleName = "repl";
const std::string EntryName = "repl_entry";   // the function around an entry
const std::string TargetName = "repl_target"; // the variable an entry stores into
// Its text never is in a file of this name, but its imports are looked for from here.
const std::string RootFile = "repl.anv";

int depthChange(const Token& token) {
    if (token.is("LParen") || token.is("LBracket") || token.is("LBrace"))
        return 1;
    if (token.is("RParen") || token.is("RBracket") || token.is("RBrace"))
        return -1;
    return 0;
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

/// A program's errors, without line numbers where they would count lines that the user
/// never saw.
std::string describeErrors(const Json& answer, const std::string& source) {
    SourceManager sources;
    FileID root = sources.addFile("", source);
    std::string out;
    for (const Json& d : answer["diagnostics"].array()) {
        const Json& place = d["span"];
        if (!place.isNull() && place.at(0).number() != 0) {
            const std::string& text = d["text"].str(); // with an empty line behind it
            out += text.substr(0, text.size() - 1);
            continue;
        }
        out += "error[" + d["code"].str() + "]";
        std::string message = d["message"].str();
        uint32_t begin = uint32_t(place.at(1).number()), end = uint32_t(place.at(2).number());
        // Past the entry is only the '}' that this program added.
        bool pastEnd = !place.isNull() && begin + 2 >= source.size();
        if (size_t at = message.find("'}'"); pastEnd && at != std::string::npos)
            message.replace(at, 3, "the end of the entry");
        out += ": " + message + "\n";
        if (!place.isNull() && !pastEnd) {
            LineCol at = sources.lineCol(root, begin);
            std::string line(sources.lineText(root, at.line));
            size_t width = std::min<size_t>(end - begin, line.size() + 1 - at.col);
            out += "    " + line + "\n    " + std::string(at.col - 1, ' ') + "^" +
                   std::string(width > 1 ? width - 1 : 0, '~') + "\n";
        }
        for (const Json& help : d["help"].array())
            out += "  help: " + help.str() + "\n";
    }
    return out;
}

} // namespace

Session::Session(std::string& error) : jit_(backend::createLLVMJitSession(error)) {
    if (!jit_) {
        error = "cannot run code on this machine: " + error;
        return;
    }
    if (tool::findCompiler().empty()) {
        error = tool::NoCompiler;
        return;
    }
    jit_->define("abort", reinterpret_cast<void*>(&hostAbort), error) &&
        jit_->define("raise", reinterpret_cast<void*>(&hostRaise), error) &&
        jit_->define("signal", reinterpret_cast<void*>(&hostSignal), error);
}

const std::vector<Token>& Session::tokensOf(const std::string& text) {
    if (text != tokenized_ || tokens_.empty()) {
        std::string ignored; // running the entry will say it
        tool::TemporaryDir dir;
        auto outline =
            tool::ask("outline", RootFile, ignored, {{RootFile, dir.write(RootFile, text)}});
        tokens_ = outline ? tool::tokensOf(*outline) : std::vector<Token>{};
        tokenized_ = text;
    }
    return tokens_;
}

bool Session::isIncomplete(const std::string& text) {
    int depth = 0;
    for (const Token& token : tokensOf(text))
        depth += depthChange(token);
    return depth > 0;
}

/// Splits at the ends of statements that are not inside brackets.
std::vector<Session::Statement> Session::split(const std::string& text) {
    std::vector<Statement> out;
    std::vector<Token> current;
    int depth = 0;
    for (const Token& token : tokensOf(text)) {
        bool boundary = token.is("Terminator") || token.is("Eof");
        if (!boundary || depth > 0) {
            depth += depthChange(token);
            current.push_back(token);
        } else if (!current.empty()) {
            Range all = current.front().range;
            all.end = current.back().range.end;
            out.push_back({std::string(all.of(text)), std::move(current)});
            current.clear();
        }
    }
    return out;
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

Session::Program Session::ask(const std::string& kind, const State& state,
                              const std::string& entry) const {
    Program program;
    program.source = sourceOf(state, entry);
    std::string error;
    tool::TemporaryDir dir;
    auto answer =
        tool::ask(kind, RootFile, error, {{RootFile, dir.write(RootFile, program.source)}});
    if (!answer) {
        program.errors = {false, "error: " + error + "\n"};
        return program;
    }
    program.answer = std::move(*answer);
    if (tool::hasErrors(program.answer))
        program.errors = {false, describeErrors(program.answer, program.source)};
    program.types = readTypes(program.answer["types"]);
    return program;
}

Session::Result Session::run(const State& state, const std::string& code) {
    Program program = ask("mir", state, code);
    if (!program.errors.ok)
        return program.errors;
    SourceManager sources;
    DiagnosticEngine diags(sources);
    mir::ParsedModule parsed;
    if (!mir::parse(sources.addFile("mir", program.answer["mir"].str()), sources, parsed, diags))
        return {false, diags.renderAll()};
    mir::Module& module = parsed.module;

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

std::string Session::spell(const Type* type, const Program& program, Result& result) const {
    using K = Type::Kind;
    switch (type->kind) {
    case K::Pointer:
        return "^" + spell(type->element, program, result);
    case K::Slice:
        return type->isStr() ? "str" : "[]" + spell(type->element, program, result);
    case K::Array:
        return "[" + std::to_string(type->size) + "]" + spell(type->element, program, result);
    case K::Function: {
        std::string out = "fn(";
        for (size_t i = 0; i < type->parameters.size(); ++i)
            out += (i ? ", " : "") + spell(type->parameters[i], program, result);
        out += ")";
        if (type->returns->kind != K::Void)
            out += " -> " + spell(type->returns, program, result);
        return out;
    }
    case K::Struct:
    case K::Choice: {
        if (type->file == 0)
            return type->name;
        const Json& files = program.answer["files"];
        const std::string& module = files.at(type->file)["module"].str();
        for (const Json& use : files.at(0)["uses"].array())
            if (use["module"].str() == module)
                return module.substr(module.rfind('.') + 1) + "." + type->name;
        result = {false, "error: this has type '" + module + "." + type->name + "'; enter 'use " +
                             module + "' first\n"};
        return "";
    }
    case K::Primitive:
        return type->name;
    default:
        return "void";
    }
}

namespace {

/// Whether it mentions a struct or choice declared in the session.
bool ofSession(const Type* type) {
    using K = Type::Kind;
    switch (type->kind) {
    case K::Struct:
    case K::Choice:
        return type->file == 0;
    case K::Pointer:
    case K::Array:
    case K::Slice:
        return ofSession(type->element);
    case K::Function:
        return ofSession(type->returns) ||
               std::any_of(type->parameters.begin(), type->parameters.end(), ofSession);
    default:
        return false;
    }
}

const Type* typeAt(const std::vector<Type>& types, const Json& index) {
    return &types[std::min(size_t(index.number()), types.size() - 1)];
}

} // namespace

// ---------------------------------------------------------------------------
// Entries
// ---------------------------------------------------------------------------

Session::Result Session::eval(const std::string& text) {
    Result all;
    for (const Statement& statement : split(text)) {
        Result one = evalOne(statement);
        all.output += one.output;
        all.ok = one.ok;
        if (!one.ok)
            break;
    }
    return all;
}

Session::Result Session::evalOne(const Statement& statement) {
    const std::string& text = statement.text;
    const std::vector<Token>& tokens = statement.tokens;
    // 'pub' means nothing here, but pasted code has it.
    if (tokens.size() > 1 && tokens[1].is("Identifier") && text.rfind("pub ", 0) == 0) {
        size_t skip = tokens[1].range.begin - tokens[0].range.begin;
        return evalOne({text.substr(skip), {tokens.begin() + 1, tokens.end()}});
    }
    if (tokens[0].is("KwUse"))
        return evalUse(text);
    if (tokens.size() > 1 && tokens[0].is("Identifier") && tokens[1].is("ColonColon"))
        return evalDecl(text.substr(0, tokens[0].range.end - tokens[0].range.begin), statement);

    Program program = check(state_, text);
    if (!program.errors.ok)
        return program.errors;
    const Json& statements = program.answer["statements"];
    if (statements.array().size() == 1) {
        const Json& only = statements.at(0);
        if (only["kind"].str() == "variable")
            return evalVar(only, program);
        const Type* type = typeAt(program.types, only["type"]);
        if (only["kind"].str() == "expression" && type->kind != Type::Kind::Void)
            return evalExpression(text, type, program);
    }
    return run(state_, text);
}

Session::Result Session::evalUse(const std::string& text) {
    State next = state_;
    if (std::find(next.uses.begin(), next.uses.end(), text) == next.uses.end())
        next.uses.push_back(text);
    Program program = check(next, "");
    if (!program.errors.ok)
        return program.errors;
    state_ = std::move(next);
    return {};
}

Session::Result Session::evalDecl(const std::string& name, const Statement& statement) {
    const std::string& text = statement.text;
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
        bool isFunction = statement.tokens.size() > 2 && statement.tokens[2].is("KwFn");
        if (!isFunction)
            std::erase_if(next.vars, [&](const Var& var) {
                if (var.ofSessionType)
                    result.output += "'" + var.name + "' is gone, because '" + name + "' changed\n";
                return var.ofSessionType;
            });
    }
    // The name may have been a variable.
    std::erase_if(next.vars, [&](const Var& var) { return var.name == name; });

    Result compiled = run(next, "");
    if (!compiled.ok)
        return compiled;
    state_ = std::move(next);
    return result;
}

Session::Result Session::evalVar(const Json& declaration, const Program& program) {
    const std::string& name = declaration["name"].str();
    const Type* type = typeAt(program.types, declaration["type"]);
    Result result;
    std::string spelled = spell(type, program, result);
    if (!result.ok)
        return result;

    // The initializer may use a variable that this one replaces, so the new one goes by
    // another name until it has its value.
    Var var{TargetName, spelled, "var" + std::to_string(counter_++),
            ofSession(type)};
    State next = state_;
    next.vars.push_back(var);
    std::string entry;
    if (const Json& value = declaration["value"]; !value.isNull())
        entry = TargetName + " = " + std::string(Range(value).of(program.source));
    result = run(next, entry);
    if (!result.ok)
        return result;

    next.vars.pop_back();
    std::erase_if(next.vars, [&](const Var& old) { return old.name == name; });
    size_t declsBefore = next.decls.size();
    std::erase_if(next.decls, [&](const Decl& old) { return old.name == name; });
    if (next.decls.size() != declsBefore)
        ++next.generation;
    var.name = name;
    next.vars.push_back(var);
    // Replacing a function or type by a variable can break what used it.
    Program after = check(next, "");
    if (!after.errors.ok)
        return after.errors;
    // Functions refer to a variable by name; compile them again if it moved.
    ++next.generation;
    state_ = std::move(next);
    return result;
}

Session::Result Session::evalExpression(const std::string& text, const Type* type,
                                        const Program& program) {
    Result result;
    std::string spelled = spell(type, program, result);
    if (!result.ok)
        return result;
    std::string link = "value" + std::to_string(counter_++);
    State next = state_;
    next.vars.push_back({TargetName, spelled, link, false});
    result = run(next, TargetName + " = " + text);
    if (!result.ok)
        return result;
    void* data = jit_->find(link, result.output);
    if (!data)
        return {false, "error: " + result.output + "\n"};
    result.output = formatValue(data, type) + "  # " + spelled + "\n";
    return result;
}

Session::Result Session::typeOf(const std::string& expression) {
    Program program = check(state_, expression);
    if (!program.errors.ok)
        return program.errors;
    const Json& statements = program.answer["statements"];
    if (statements.array().size() != 1 || statements.at(0)["kind"].str() != "expression")
        return {false, "error: ':type' needs one expression\n"};
    const Type* type = typeAt(program.types, statements.at(0)["type"]);
    Result result;
    std::string spelled =
        type->kind == Type::Kind::Void ? "nothing" : spell(type, program, result);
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
