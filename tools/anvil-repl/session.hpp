#pragma once

// The state of a REPL and the meaning of one entry (D-0036). Every entry becomes a small
// whole program, made of the declarations so far and a function holding the entry, which
// goes through the ordinary front end. What earlier entries already compiled is left out
// of the code that is generated.

#include "anvil/backend/backend.hpp"

#include <memory>
#include <set>
#include <string>
#include <vector>

namespace anvil::sema {
struct Type;
}

namespace anvil::repl {

/// Whether `text` ends inside a bracket, so that more lines have to follow.
bool isIncomplete(const std::string& text);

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
    struct Program;

    std::string sourceOf(const State& state, const std::string& entry) const;
    std::unique_ptr<Program> check(const State& state, const std::string& entry) const;
    /// Generates code for the program and runs its entry function.
    Result run(const State& state, Program& program);

    Result evalOne(const std::string& text);
    Result evalUse(const std::string& text);
    Result evalDecl(const std::string& name, const std::string& text);
    Result evalVar(const std::string& text, Program& program);
    Result evalExpression(const std::string& text, const sema::Type* type, const Program& program);

    /// The type as source that means the same in the session; empty, with a message in
    /// `result`, when a module it comes from has not been imported.
    std::string spell(const sema::Type* type, const Program& program, Result& result) const;

    State state_;
    std::unique_ptr<backend::JitSession> jit_;
    std::set<std::string> defined_; // symbols the JIT has
    int counter_ = 0;               // makes symbol names unique
};

} // namespace anvil::repl
