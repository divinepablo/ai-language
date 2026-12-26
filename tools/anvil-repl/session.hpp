#pragma once

// The state of a REPL and the meaning of one entry (D-0036). Every entry becomes a small
// whole program, made of the declarations so far and a function holding the entry, which
// `anvilc1` checks and turns into MIR (D-0046). That is compiled and run in this process,
// leaving out what earlier entries already compiled.

#include "compiler.hpp"
#include "types.hpp"

#include "anvil/backend/backend.hpp"

#include <memory>
#include <set>
#include <string>
#include <vector>

namespace anvil::repl {

class Session {
  public:
    /// Check `error` afterwards: empty means the session can be used.
    explicit Session(std::string& error);

    struct Result {
        bool ok = true;
        std::string output; // a value, a message or errors; ends in a newline if not empty
    };

    /// Runs one or more statements, declarations, imports or expressions. Stops at the
    /// first that fails, which leaves the session as it was before that one.
    Result eval(const std::string& text);

    /// Whether `text` ends inside a bracket, so that more lines have to follow.
    bool isIncomplete(const std::string& text);

    /// The type of an expression, without running it.
    Result typeOf(const std::string& expression);

    /// Everything the session has defined, as source.
    std::string listing() const;

  private:
    struct Decl {
        std::string name;
        std::string text;
    };
    struct Var {
        std::string name;
        std::string type;   // as source
        std::string link;   // its symbol in the JIT
        bool ofSessionType; // mentions a struct or choice declared here
    };
    struct State {
        std::vector<std::string> uses; // "use std.io"
        std::vector<Decl> decls;
        std::vector<Var> vars;
        int generation = 0; // goes up when a declaration is replaced
    };
    /// One of an entry's statements.
    struct Statement {
        std::string text;
        std::vector<tool::Token> tokens; // ranges count from the start of the entry
    };
    /// What the compiler says about the session's declarations and an entry.
    struct Program {
        std::string source;
        tool::Json answer;
        std::vector<Type> types;
        Result errors; // or `ok`
    };

    const std::vector<tool::Token>& tokensOf(const std::string& text);
    std::vector<Statement> split(const std::string& text);

    std::string sourceOf(const State& state, const std::string& entry) const;
    Program ask(const std::string& kind, const State& state, const std::string& entry) const;
    Program check(const State& state, const std::string& entry) const {
        return ask("statements", state, entry);
    }
    /// Generates code for the declarations and the entry, and runs the entry.
    Result run(const State& state, const std::string& entry);

    Result evalOne(const Statement& statement);
    Result evalUse(const std::string& text);
    Result evalDecl(const std::string& name, const Statement& statement);
    Result evalVar(const tool::Json& declaration, const Program& program);
    Result evalExpression(const std::string& text, const Type* type, const Program& program);

    /// The type as source that means the same in the session; empty, with a message in
    /// `result`, when a module it comes from has not been imported.
    std::string spell(const Type* type, const Program& program, Result& result) const;

    State state_;
    std::string tokenized_; // what tokens_ are of
    std::vector<tool::Token> tokens_;
    std::unique_ptr<backend::JitSession> jit_;
    std::set<std::string> defined_; // symbols the JIT has
    int counter_ = 0;               // makes symbol names unique
};

} // namespace anvil::repl
