#include "anvil/sema/sema.hpp"

#include <algorithm>
#include <cassert>
#include <deque>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace anvil::sema {

namespace {

template <class... Ts> struct Overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts> Overloaded(Ts...) -> Overloaded<Ts...>;

PrimKind primKindFor(TokenKind keyword) {
    switch (keyword) {
    case TokenKind::KwI8: return PrimKind::I8;
    case TokenKind::KwI16: return PrimKind::I16;
    case TokenKind::KwI32: return PrimKind::I32;
    case TokenKind::KwI64: return PrimKind::I64;
    case TokenKind::KwU8: return PrimKind::U8;
    case TokenKind::KwU16: return PrimKind::U16;
    case TokenKind::KwU32: return PrimKind::U32;
    case TokenKind::KwU64: return PrimKind::U64;
    case TokenKind::KwF32: return PrimKind::F32;
    case TokenKind::KwF64: return PrimKind::F64;
    case TokenKind::KwBool: return PrimKind::Bool;
    case TokenKind::KwUsize: return PrimKind::Usize;
    case TokenKind::KwIsize: return PrimKind::Isize;
    default: assert(false && "not a primitive type keyword"); return PrimKind::I32;
    }
}

bool intLitFits(uint64_t value, PrimKind kind) {
    switch (kind) {
    case PrimKind::I8: return value <= 127;
    case PrimKind::I16: return value <= 32767;
    case PrimKind::I32: return value <= 2147483647ULL;
    case PrimKind::I64:
    case PrimKind::Isize: return value <= 9223372036854775807ULL;
    case PrimKind::U8: return value <= 255;
    case PrimKind::U16: return value <= 65535;
    case PrimKind::U32: return value <= 4294967295ULL;
    case PrimKind::U64:
    case PrimKind::Usize: return true;
    default: return false;
    }
}

/// Fit check for a negated integer literal (magnitude form): -128 fits i8.
bool negIntLitFits(uint64_t magnitude, PrimKind kind) {
    switch (kind) {
    case PrimKind::I8: return magnitude <= 128;
    case PrimKind::I16: return magnitude <= 32768;
    case PrimKind::I32: return magnitude <= 2147483648ULL;
    case PrimKind::I64:
    case PrimKind::Isize: return magnitude <= 9223372036854775808ULL;
    default: return false;
    }
}

/// Levenshtein distance, abandoned once it exceeds `limit` (returns limit + 1).
/// Used only to decide whether a typo suggestion is plausible.
size_t editDistance(std::string_view a, std::string_view b, size_t limit) {
    if (a.size() > b.size())
        std::swap(a, b);
    if (b.size() - a.size() > limit)
        return limit + 1;

    std::vector<size_t> row(a.size() + 1);
    for (size_t i = 0; i <= a.size(); ++i)
        row[i] = i;

    for (size_t j = 1; j <= b.size(); ++j) {
        size_t diagonal = row[0];
        row[0] = j;
        size_t best = row[0];
        for (size_t i = 1; i <= a.size(); ++i) {
            size_t previousDiagonal = row[i];
            size_t cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            row[i] = std::min({row[i] + 1, row[i - 1] + 1, diagonal + cost});
            diagonal = previousDiagonal;
            best = std::min(best, row[i]);
        }
        if (best > limit)
            return limit + 1;
    }
    return row[a.size()];
}

/// How far a suggestion may stray from what the user typed. Names of one or
/// two characters get a budget of zero: every short name is within edit
/// distance 1 of every other, so guessing there is noise, not help.
size_t suggestionLimit(size_t length) {
    if (length <= 2)
        return 0;
    if (length <= 4)
        return 1;
    if (length <= 8)
        return 2;
    return 3;
}

/// Best candidate from `names`, or empty when nothing is close enough.
std::string closestName(const std::string& typed, const std::vector<std::string>& names) {
    size_t limit = suggestionLimit(typed.size());
    std::string best;
    size_t bestDistance = limit + 1;
    for (const std::string& candidate : names) {
        size_t distance = editDistance(typed, candidate, limit);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = candidate;
        }
    }
    return bestDistance <= limit ? best : std::string{};
}

/// Appends "; did you mean 'x'?" when a plausible candidate exists.
std::string withSuggestion(std::string message, const std::string& suggestion) {
    if (suggestion.empty())
        return message;
    return message + "; did you mean '" + suggestion + "'?";
}

bool isLiteralLike(const ast::Expr& expr) {
    if (std::holds_alternative<ast::IntLitExpr>(expr.node) ||
        std::holds_alternative<ast::FloatLitExpr>(expr.node) ||
        std::holds_alternative<ast::CharLitExpr>(expr.node))
        return true;
    if (const auto* unary = std::get_if<ast::UnaryExpr>(&expr.node))
        return unary->op == ast::UnaryOp::Neg && isLiteralLike(*unary->operand);
    return false;
}

class Checker {
public:
    Checker(DiagnosticEngine& diags, SemaResult& result)
        : diags_(diags), r_(result), ctx_(result.types) {
        // `str` is the builtin name for []u8 — the length-carrying string type
        // (D-0017). Lives below every module scope.
        Symbol* strSym = makeSymbol(Symbol::Kind::TypeName, "str", Span{});
        strSym->type = ctx_.sliceOf(ctx_.prim(PrimKind::U8));
        builtins_["str"] = strSym;
    }

    void run(const std::vector<const ast::SourceFile*>& files) {
        files_ = files;
        moduleScopes_.resize(files.size());
        for (uint32_t i = 0; i < files.size(); ++i) {
            std::string name = joinPath(files[i]->moduleName);
            if (!name.empty())
                moduleByName_[name] = i;
        }
        for (uint32_t i = 0; i < files.size(); ++i)
            collectTopLevel(*files[i], i);
        for (uint32_t i = 0; i < files.size(); ++i)
            bindUses(*files[i], i);
        resolveTypeDefs();
        checkStructCycles();
        resolveSignaturesAndConstants();
        checkBodies();
    }

private:
    using Scope = std::unordered_map<std::string, Symbol*>;

    DiagnosticEngine& diags_;
    SemaResult& r_;
    TypeContext& ctx_;

    std::vector<const ast::SourceFile*> files_;
    Scope builtins_;
    std::vector<Scope> moduleScopes_;
    std::unordered_map<std::string, uint32_t> moduleByName_;
    std::deque<Scope> localPool_;
    std::vector<Scope*> scopes_; // [builtins, module, locals...]

    const Type* currentReturn_ = nullptr;
    std::string currentFnName_;
    int loopDepth_ = 0;

    std::vector<std::pair<const ast::StructDecl*, Type*>> structs_;
    std::vector<std::pair<const ast::ChoiceDecl*, Type*>> choices_;
    std::vector<std::pair<const ast::FnDecl*, Symbol*>> fns_;
    std::vector<std::pair<const ast::ConstDecl*, Symbol*>> consts_;
    std::vector<std::pair<const ast::VarDecl*, Symbol*>> globals_;
    // Which file each entry came from, parallel to the vectors above; the
    // passes re-enter that module's scope before resolving anything.
    std::vector<uint32_t> structFiles_, choiceFiles_, fnFiles_, constFiles_, globalFiles_;

    // Constants are evaluated when first needed, so that their order does not
    // matter (D-0041). Failed means its error has been reported.
    enum class ConstState { Waiting, Active, Done, Failed };
    struct ConstEval {
        const ast::ConstDecl* decl;
        uint32_t file;
        ConstState state = ConstState::Waiting;
    };
    std::unordered_map<const Symbol*, ConstEval> constEvals_;
    uint32_t currentFile_ = 0;
    // Set when folding fails because of a constant in the Failed state; the
    // expression using it then needs no error of its own.
    bool foldBlocked_ = false;

    static std::string joinPath(const std::vector<std::string>& parts) {
        std::string out;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i > 0)
                out += ".";
            out += parts[i];
        }
        return out;
    }

    /// Scope stack for working inside one module: builtins, then its scope.
    void enterModule(uint32_t file) {
        currentFile_ = file;
        scopes_.clear();
        localPool_.clear();
        scopes_.push_back(&builtins_);
        scopes_.push_back(&moduleScopes_[file]);
    }

    void pushScope() {
        localPool_.emplace_back();
        scopes_.push_back(&localPool_.back());
    }

    void popScope() {
        scopes_.pop_back();
        localPool_.pop_back();
    }

    // -----------------------------------------------------------------------
    // Infrastructure
    // -----------------------------------------------------------------------

    DiagnosticBuilder error(Span span, std::string message) {
        return diags_.error(span, std::move(message));
    }

    /// Names currently visible for which `accept` holds — the candidate pool
    /// for "did you mean" suggestions.
    template <class Predicate>
    std::vector<std::string> visibleNames(Predicate accept) const {
        std::vector<std::string> names;
        for (const Scope* scope : scopes_) {
            for (const auto& [name, sym] : *scope) {
                if (accept(*sym))
                    names.push_back(name);
            }
        }
        return names;
    }

    template <class Predicate>
    std::string suggestFor(const std::string& typed, Predicate accept) const {
        return closestName(typed, visibleNames(accept));
    }

    Symbol* makeSymbol(Symbol::Kind kind, std::string name, Span span) {
        r_.symbols.push_back(std::make_unique<Symbol>());
        Symbol* sym = r_.symbols.back().get();
        sym->kind = kind;
        sym->name = std::move(name);
        sym->span = span;
        return sym;
    }

    Symbol* lookup(const std::string& name) {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            auto found = (*it)->find(name);
            if (found != (*it)->end())
                return found->second;
        }
        return nullptr;
    }

    /// Declares in the innermost scope; duplicate names in the same scope error.
    Symbol* declare(Symbol::Kind kind, const std::string& name, Span span) {
        Scope& scope = *scopes_.back();
        if (scope.count(name)) {
            Symbol* previous = scope[name];
            auto diag = error(span, "redeclaration of '" + name + "'");
            if (previous->span.isValid())
                diag.note(previous->span, "previous declaration of '" + name + "' here");
            return previous;
        }
        Symbol* sym = makeSymbol(kind, name, span);
        scope[name] = sym;
        return sym;
    }

    const Type* annotate(const ast::Expr& expr, const Type* type) {
        r_.exprTypes[&expr] = type;
        return type;
    }

    /// Reports a type mismatch unless the types agree. Returns the diagnostic
    /// so callers can point at the declaration that set the expectation.
    std::optional<DiagnosticBuilder> requireMatch(const Type* want, const Type* got, Span span,
                                                  const std::string& what) {
        if (want->isError() || got->isError() || want == got)
            return std::nullopt;
        return error(span, what + ": expected '" + typeToString(want) + "', found '" +
                               typeToString(got) + "'");
    }

    // -----------------------------------------------------------------------
    // Pass 0: collect top-level names
    // -----------------------------------------------------------------------

    void collectTopLevel(const ast::SourceFile& file, uint32_t fileIndex) {
        enterModule(fileIndex);
        std::string moduleName = joinPath(file.moduleName);
        // Link names: "<module>.<name>" keeps symbols unique across modules;
        // extern functions keep their C names, and the root module's `main`
        // stays `main` so the C runtime finds it.
        auto linkNameFor = [&](const std::string& name, bool isExtern) {
            if (isExtern)
                return name;
            if (fileIndex == 0 && name == "main")
                return name;
            return moduleName.empty() ? name : moduleName + "." + name;
        };

        for (const ast::Decl& decl : file.decls) {
            std::visit(Overloaded{
                           [&](const ast::FnDecl& fn) {
                               Symbol* sym = declare(Symbol::Kind::Fn, fn.name, fn.nameSpan);
                               sym->fnDecl = &fn;
                               sym->isGlobal = true;
                               sym->linkName = linkNameFor(fn.name, fn.isExtern);
                               fns_.push_back({&fn, sym});
                               fnFiles_.push_back(fileIndex);
                               r_.declSymbols[&fn] = sym;
                           },
                           [&](const ast::StructDecl& s) {
                               Symbol* sym =
                                   declare(Symbol::Kind::TypeName, s.name, s.nameSpan);
                               Type* type = ctx_.declareStruct(&s, s.name);
                               sym->type = type;
                               structs_.push_back({&s, type});
                               structFiles_.push_back(fileIndex);
                           },
                           [&](const ast::ChoiceDecl& c) {
                               Symbol* sym =
                                   declare(Symbol::Kind::TypeName, c.name, c.nameSpan);
                               Type* type = ctx_.declareChoice(&c, c.name);
                               sym->type = type;
                               choices_.push_back({&c, type});
                               choiceFiles_.push_back(fileIndex);
                           },
                           [&](const ast::ConstDecl& c) {
                               Symbol* sym = declare(Symbol::Kind::Const, c.name, c.nameSpan);
                               sym->isGlobal = true;
                               consts_.push_back({&c, sym});
                               constFiles_.push_back(fileIndex);
                               constEvals_.emplace(sym, ConstEval{&c, fileIndex});
                               r_.declSymbols[&c] = sym;
                           },
                           [&](const ast::GlobalDecl& g) {
                               Symbol* sym =
                                   declare(Symbol::Kind::Var, g.decl.name, g.decl.nameSpan);
                               sym->isGlobal = true;
                               sym->linkName = linkNameFor(g.decl.name, false);
                               globals_.push_back({&g.decl, sym});
                               globalFiles_.push_back(fileIndex);
                               r_.declSymbols[&g.decl] = sym;
                           },
                       },
                       decl.node);
        }
    }

    void bindUses(const ast::SourceFile& file, uint32_t fileIndex) {
        enterModule(fileIndex);
        for (const ast::UseDecl& use : file.uses) {
            std::string target = joinPath(use.path);
            auto it = moduleByName_.find(target);
            if (it == moduleByName_.end()) {
                error(use.span, "module '" + target + "' is not part of this compilation");
                continue;
            }
            Symbol* alias = declare(Symbol::Kind::Module, use.path.back(), use.span);
            alias->moduleIndex = it->second;
        }
    }

    // -----------------------------------------------------------------------
    // Pass 1: struct fields / choice cases
    // -----------------------------------------------------------------------

    void resolveTypeDefs() {
        for (size_t i = 0; i < structs_.size(); ++i) {
            enterModule(structFiles_[i]);
            auto& [decl, type] = structs_[i];
            std::unordered_map<std::string, Span> seen;
            for (const ast::FieldDef& field : decl->fields) {
                auto [previous, inserted] = seen.emplace(field.name, field.nameSpan);
                if (!inserted)
                    error(field.nameSpan,
                          "duplicate field '" + field.name + "' in struct '" + decl->name + "'")
                        .note(previous->second, "first declared here");
                type->fields.push_back(
                    Type::Field{field.name, field.nameSpan, resolveType(field.type)});
            }
        }
        for (size_t i = 0; i < choices_.size(); ++i) {
            enterModule(choiceFiles_[i]);
            auto& [decl, type] = choices_[i];
            std::unordered_set<std::string> seenCases;
            for (const ast::ChoiceCase& c : decl->cases) {
                if (!seenCases.insert(c.name).second)
                    error(c.nameSpan,
                          "duplicate case '" + c.name + "' in choice '" + decl->name + "'");
                Type::Case caseInfo{c.name, c.nameSpan, {}, nullptr};
                std::unordered_set<std::string> seenFields;
                for (const ast::FieldDef& field : c.fields) {
                    if (!seenFields.insert(field.name).second)
                        error(field.nameSpan, "duplicate field '" + field.name + "' in case '" +
                                                  c.name + "'");
                    caseInfo.fields.push_back(
                        Type::Field{field.name, field.nameSpan, resolveType(field.type)});
                }
                if (!caseInfo.fields.empty()) {
                    // Each payload gets a synthesized struct type, so payload
                    // members are addressed exactly like struct fields.
                    Type* payload = ctx_.anonymousStruct(decl->name + "." + c.name);
                    payload->fields = caseInfo.fields;
                    caseInfo.payloadStruct = payload;
                }
                type->cases.push_back(std::move(caseInfo));
            }
        }
    }

    void checkStructCycles() {
        std::unordered_map<const Type*, int> state; // 0/absent=unvisited, 1=visiting, 2=done
        for (auto& [decl, type] : structs_) {
            // One report per cycle, at the declaration that rooted the search.
            if (byValueCycleDfs(type, state))
                error(decl->nameSpan, "struct '" + type->name + "' contains itself by value");
        }
        for (auto& [decl, type] : choices_) {
            if (byValueCycleDfs(type, state))
                error(decl->nameSpan, "choice '" + type->name + "' contains itself by value");
        }
    }

    bool byValueCycleDfs(const Type* type, std::unordered_map<const Type*, int>& state) {
        int& s = state[type];
        if (s == 2)
            return false;
        if (s == 1)
            return true; // found a by-value cycle
        s = 1;
        bool cyclic = false;
        auto visitField = [&](const Type* ft) {
            while (ft->kind == Type::Kind::Array)
                ft = ft->element; // arrays embed elements by value
            return (ft->kind == Type::Kind::Struct || ft->kind == Type::Kind::Choice) &&
                   byValueCycleDfs(ft, state);
        };
        for (const Type::Field& field : type->fields) {
            if (visitField(field.type)) {
                cyclic = true;
                break;
            }
        }
        if (!cyclic) {
            for (const Type::Case& c : type->cases) {
                for (const Type::Field& field : c.fields) {
                    if (visitField(field.type)) {
                        cyclic = true;
                        break;
                    }
                }
                if (cyclic)
                    break;
            }
        }
        state[type] = 2;
        return cyclic;
    }

    // -----------------------------------------------------------------------
    // Pass 2: signatures, constants, globals
    // -----------------------------------------------------------------------

    static bool isAggregateType(const Type* type) {
        switch (type->kind) {
        case Type::Kind::Struct:
        case Type::Kind::Choice:
        case Type::Kind::Array:
        case Type::Kind::Slice:
            return true;
        default:
            return false;
        }
    }

    void resolveSignaturesAndConstants() {
        for (size_t i = 0; i < fns_.size(); ++i) {
            enterModule(fnFiles_[i]);
            auto& [decl, sym] = fns_[i];
            std::vector<const Type*> params;
            std::unordered_map<std::string, Span> seen;
            for (const ast::Param& param : decl->params) {
                auto [previous, inserted] = seen.emplace(param.name, param.nameSpan);
                if (!inserted)
                    error(param.nameSpan, "duplicate parameter '" + param.name + "'")
                        .note(previous->second, "first declared here");
                const Type* pt = resolveType(param.type);
                // Anvil's internal aggregate passing is not the platform's C
                // struct ABI (D-0017); at the FFI boundary, pass pointers.
                if (decl->isExtern && isAggregateType(pt))
                    error(param.nameSpan, "extern functions cannot take '" + typeToString(pt) +
                                              "' by value; pass a pointer instead");
                params.push_back(pt);
            }
            const Type* ret =
                decl->returnType ? resolveType(*decl->returnType) : ctx_.voidType();
            if (decl->isExtern && isAggregateType(ret))
                error(decl->nameSpan, "extern functions cannot return '" + typeToString(ret) +
                                          "' by value");
            sym->type = ctx_.fnType(std::move(params), ret);
        }
        for (size_t i = 0; i < consts_.size(); ++i) {
            enterModule(constFiles_[i]);
            evaluateConstant(*consts_[i].second);
        }
        for (size_t i = 0; i < globals_.size(); ++i) {
            enterModule(globalFiles_[i]);
            auto& [decl, sym] = globals_[i];
            const Type* declared = nullptr;
            if (decl->type)
                declared = resolveType(*decl->type);
            if (decl->init) {
                const Type* it = check(*decl->init, declared);
                if (declared)
                    requireMatch(declared, it, decl->init->span, "initializer");
                else if (it->isVoid()) {
                    error(decl->init->span,
                          "cannot infer a type from an expression that returns nothing");
                    it = ctx_.errorType();
                }
                sym->type = declared ? declared : it;
                Symbol scratch;
                foldBlocked_ = false;
                if (!initConstantSymbol(scratch, *decl->init) && !foldBlocked_)
                    error(decl->init->span, "global initializer must be a constant expression");
                sym->constIsFloat = scratch.constIsFloat;
                sym->constInt = scratch.constInt;
                sym->constFloat = scratch.constFloat;
            } else {
                sym->type = declared ? declared : ctx_.errorType(); // zero-initialized
            }
        }
    }

    /// Evaluates a `::` constant unless that has been done, in the module that
    /// declares it. Only used before any function body is checked, so the scope
    /// stack never holds more than a module.
    void evaluateConstant(Symbol& sym) {
        ConstEval& eval = constEvals_.at(&sym);
        if (eval.state == ConstState::Active) {
            error(sym.span, "constant '" + sym.name + "' is defined in terms of itself");
            eval.state = ConstState::Failed;
        }
        if (eval.state != ConstState::Waiting)
            return;
        eval.state = ConstState::Active;
        uint32_t usingFile = currentFile_;
        bool usingBlocked = foldBlocked_;
        enterModule(eval.file);
        foldBlocked_ = false;
        bool ok = initConstantSymbol(sym, eval.decl->value);
        if (!ok && !foldBlocked_)
            error(eval.decl->value.span, "constant initializer must be a constant expression");
        eval.state = ok ? ConstState::Done : ConstState::Failed;
        foldBlocked_ = usingBlocked;
        enterModule(usingFile);
    }

    /// The integer value of a name used in a constant expression.
    std::optional<uint64_t> foldSymbol(Symbol* sym) {
        if (!sym || sym->kind != Symbol::Kind::Const)
            return std::nullopt;
        evaluateConstant(*sym);
        if (constEvals_.at(sym).state == ConstState::Failed) {
            foldBlocked_ = true;
            return std::nullopt;
        }
        if (sym->constIsFloat)
            return std::nullopt;
        return sym->constInt;
    }

    /// Fills a symbol's constant payload from an initializer expression.
    /// Handles folded integers, float literals (optionally negated), and bools.
    bool initConstantSymbol(Symbol& sym, const ast::Expr& value) {
        if (auto folded = foldInt(value)) {
            sym.constIsFloat = false;
            sym.constInt = *folded;
            if (!sym.type)
                sym.type = intLitFits(*folded, PrimKind::I32)   ? ctx_.prim(PrimKind::I32)
                           : intLitFits(*folded, PrimKind::I64) ? ctx_.prim(PrimKind::I64)
                                                                : ctx_.prim(PrimKind::U64);
            return true;
        }
        if (auto floatVal = foldFloatLit(value)) {
            sym.constIsFloat = true;
            sym.constFloat = *floatVal;
            if (!sym.type)
                sym.type = ctx_.prim(PrimKind::F64);
            return true;
        }
        if (const auto* boolLit = std::get_if<ast::BoolLitExpr>(&value.node)) {
            sym.constIsFloat = false;
            sym.constInt = boolLit->value ? 1 : 0;
            if (!sym.type)
                sym.type = ctx_.boolType();
            return true;
        }
        return false;
    }

    std::optional<double> foldFloatLit(const ast::Expr& expr) {
        if (const auto* lit = std::get_if<ast::FloatLitExpr>(&expr.node))
            return lit->value;
        if (const auto* unary = std::get_if<ast::UnaryExpr>(&expr.node)) {
            if (unary->op == ast::UnaryOp::Neg)
                if (auto inner = foldFloatLit(*unary->operand))
                    return -*inner;
        }
        return std::nullopt;
    }

    // -----------------------------------------------------------------------
    // Constant folding (integers, u64 wraparound semantics)
    // -----------------------------------------------------------------------

    std::optional<uint64_t> foldInt(const ast::Expr& expr) {
        return std::visit(
            Overloaded{
                [&](const ast::IntLitExpr& e) -> std::optional<uint64_t> { return e.value; },
                [&](const ast::CharLitExpr& e) -> std::optional<uint64_t> {
                    return static_cast<uint64_t>(e.value);
                },
                [&](const ast::IdentExpr& e) -> std::optional<uint64_t> {
                    return foldSymbol(lookup(e.name));
                },
                [&](const ast::FieldExpr& e) -> std::optional<uint64_t> {
                    // `module.NAME`; nothing else with a dot is constant.
                    const auto* base = std::get_if<ast::IdentExpr>(&e.base->node);
                    Symbol* moduleSym = base ? lookup(base->name) : nullptr;
                    if (!moduleSym || moduleSym->kind != Symbol::Kind::Module)
                        return std::nullopt;
                    return foldSymbol(moduleMember(moduleSym->moduleIndex, e.field));
                },
                [&](const ast::UnaryExpr& e) -> std::optional<uint64_t> {
                    auto v = foldInt(*e.operand);
                    if (!v)
                        return std::nullopt;
                    switch (e.op) {
                    case ast::UnaryOp::Neg: return 0 - *v;
                    case ast::UnaryOp::BitNot: return ~*v;
                    default: return std::nullopt;
                    }
                },
                [&](const ast::BinaryExpr& e) -> std::optional<uint64_t> {
                    auto l = foldInt(*e.lhs);
                    auto rv = foldInt(*e.rhs);
                    if (!l || !rv)
                        return std::nullopt;
                    switch (e.op) {
                    case ast::BinaryOp::Add: return *l + *rv;
                    case ast::BinaryOp::Sub: return *l - *rv;
                    case ast::BinaryOp::Mul: return *l * *rv;
                    case ast::BinaryOp::Div:
                        return *rv == 0 ? std::nullopt : std::optional<uint64_t>(*l / *rv);
                    case ast::BinaryOp::Rem:
                        return *rv == 0 ? std::nullopt : std::optional<uint64_t>(*l % *rv);
                    case ast::BinaryOp::BitAnd: return *l & *rv;
                    case ast::BinaryOp::BitOr: return *l | *rv;
                    case ast::BinaryOp::BitXor: return *l ^ *rv;
                    case ast::BinaryOp::Shl: return *rv >= 64 ? 0 : *l << *rv;
                    case ast::BinaryOp::Shr: return *rv >= 64 ? 0 : *l >> *rv;
                    default: return std::nullopt;
                    }
                },
                [&](const auto&) -> std::optional<uint64_t> { return std::nullopt; },
            },
            expr.node);
    }

    // -----------------------------------------------------------------------
    // Type resolution
    // -----------------------------------------------------------------------

    const Type* resolveType(const ast::TypeExpr& typeExpr) {
        const Type* resolved = std::visit(
            Overloaded{
                [&](const ast::PrimitiveType& t) -> const Type* {
                    return ctx_.prim(primKindFor(t.keyword));
                },
                [&](const ast::NamedType& t) -> const Type* {
                    if (!t.qualifier.empty()) {
                        Symbol* moduleSym = lookup(t.qualifier);
                        if (!moduleSym || moduleSym->kind != Symbol::Kind::Module) {
                            error(typeExpr.span, "'" + t.qualifier + "' is not an imported "
                                                 "module");
                            return ctx_.errorType();
                        }
                        Symbol* member = moduleMember(moduleSym->moduleIndex, t.name);
                        if (!member || member->kind != Symbol::Kind::TypeName) {
                            error(typeExpr.span, "module '" + t.qualifier +
                                                     "' has no type '" + t.name + "'");
                            return ctx_.errorType();
                        }
                        return member->type;
                    }
                    Symbol* sym = lookup(t.name);
                    if (!sym) {
                        error(typeExpr.span,
                              withSuggestion("unknown type '" + t.name + "'",
                                             suggestFor(t.name, [](const Symbol& candidate) {
                                                 return candidate.kind ==
                                                        Symbol::Kind::TypeName;
                                             })));
                        return ctx_.errorType();
                    }
                    if (sym->kind != Symbol::Kind::TypeName) {
                        error(typeExpr.span, "'" + t.name + "' is not a type");
                        return ctx_.errorType();
                    }
                    return sym->type;
                },
                [&](const ast::PointerType& t) -> const Type* {
                    return ctx_.pointerTo(resolveType(*t.pointee));
                },
                [&](const ast::ArrayType& t) -> const Type* {
                    const Type* element = resolveType(*t.element);
                    foldBlocked_ = false;
                    auto size = foldInt(*t.size);
                    if (!size) {
                        if (!foldBlocked_)
                            error(t.size->span, "array size must be a constant expression");
                        return ctx_.errorType();
                    }
                    if (*size == 0 || *size > (uint64_t(1) << 48)) {
                        error(t.size->span, "array size must be positive");
                        return ctx_.errorType();
                    }
                    return ctx_.arrayOf(element, *size);
                },
                [&](const ast::SliceType& t) -> const Type* {
                    return ctx_.sliceOf(resolveType(*t.element));
                },
                [&](const ast::FnType& t) -> const Type* {
                    std::vector<const Type*> params;
                    for (const ast::TypeExpr& p : t.params)
                        params.push_back(resolveType(p));
                    const Type* ret =
                        t.returnType ? resolveType(*t.returnType) : ctx_.voidType();
                    return ctx_.fnType(std::move(params), ret);
                },
            },
            typeExpr.node);
        r_.typeRefs[&typeExpr] = resolved;
        return resolved;
    }

    // -----------------------------------------------------------------------
    // Pass 3: function bodies
    // -----------------------------------------------------------------------

    void checkBodies() {
        for (size_t f = 0; f < fns_.size(); ++f) {
            auto& [decl, sym] = fns_[f];
            if (!decl->body)
                continue; // extern
            enterModule(fnFiles_[f]);
            pushScope();
            for (size_t i = 0; i < decl->params.size(); ++i) {
                const ast::Param& param = decl->params[i];
                Symbol* psym = declare(Symbol::Kind::Param, param.name, param.nameSpan);
                psym->type = sym->type->fnParams[i];
                r_.declSymbols[&param] = psym;
            }
            currentReturn_ = sym->type->fnReturn;
            currentFnName_ = decl->name;
            loopDepth_ = 0;
            // Statements share the parameter scope so locals can't shadow params.
            for (const ast::Stmt& stmt : decl->body->stmts)
                checkStmt(stmt);
            if (!currentReturn_->isVoid() && !currentReturn_->isError() &&
                !blockAlwaysReturns(*decl->body))
                error(decl->nameSpan,
                      "function '" + decl->name + "' must return a value on all paths");
            popScope();
        }
    }

    void checkBlock(const ast::Block& block) {
        pushScope();
        for (const ast::Stmt& stmt : block.stmts)
            checkStmt(stmt);
        popScope();
    }

    void checkStmt(const ast::Stmt& stmt) {
        std::visit(
            Overloaded{
                [&](const ast::ExprStmt& s) { check(s.expr, nullptr); },
                [&](const ast::VarDeclStmt& s) { checkLocalVar(s.decl); },
                [&](const ast::AssignStmt& s) { checkAssign(s); },
                [&](const ast::ReturnStmt& s) { checkReturn(s, stmt.span); },
                [&](const ast::IfStmt& s) { checkIf(s); },
                [&](const ast::WhileStmt& s) {
                    checkCondition(s.cond);
                    ++loopDepth_;
                    checkBlock(s.body);
                    --loopDepth_;
                },
                [&](const ast::ForStmt& s) { checkFor(s); },
                [&](const ast::BreakStmt&) {
                    if (loopDepth_ == 0)
                        error(stmt.span, "break outside of a loop");
                },
                [&](const ast::ContinueStmt&) {
                    if (loopDepth_ == 0)
                        error(stmt.span, "continue outside of a loop");
                },
                [&](const ast::MatchStmt& s) { checkMatch(s, stmt.span); },
            },
            stmt.node);
    }

    void checkLocalVar(const ast::VarDecl& decl) {
        const Type* type = nullptr;
        if (decl.type) {
            type = resolveType(*decl.type);
            if (decl.init) {
                const Type* it = check(*decl.init, type);
                requireMatch(type, it, decl.init->span, "initializer");
            }
        } else {
            const Type* it = check(*decl.init, nullptr);
            if (it->isVoid()) {
                error(decl.init->span,
                      "cannot infer a type from an expression that returns nothing");
                it = ctx_.errorType();
            }
            type = it;
        }
        Symbol* sym = declare(Symbol::Kind::Var, decl.name, decl.nameSpan);
        sym->type = type;
        r_.declSymbols[&decl] = sym;
    }

    void checkCondition(const ast::Expr& cond) {
        const Type* t = check(cond, ctx_.boolType());
        if (!t->isError() && !isBool(t))
            error(cond.span, "condition must be 'bool', found '" + typeToString(t) + "'");
    }

    void checkIf(const ast::IfStmt& s) {
        checkCondition(s.cond);
        checkBlock(s.thenBlock);
        if (s.elseBranch) {
            std::visit(Overloaded{
                           [&](const ast::Block& b) { checkBlock(b); },
                           [&](const std::unique_ptr<ast::IfStmt>& elif) { checkIf(*elif); },
                       },
                       *s.elseBranch);
        }
    }

    void checkFor(const ast::ForStmt& s) {
        const Type* bt = check(s.rangeBegin, nullptr);
        const Type* et = check(s.rangeEnd, bt);
        if (!bt->isError() && !et->isError() && (!isInteger(bt) || bt != et))
            error(Span::merge(s.rangeBegin.span, s.rangeEnd.span),
                  "for-range bounds must be integers of the same type");
        pushScope();
        Symbol* sym = declare(Symbol::Kind::Var, s.var, s.varSpan);
        sym->type = isInteger(bt) ? bt : ctx_.errorType();
        r_.declSymbols[&s] = sym; // MIR lowering finds the loop variable here
        ++loopDepth_;
        for (const ast::Stmt& stmt : s.body.stmts)
            checkStmt(stmt);
        --loopDepth_;
        popScope();
    }

    void checkReturn(const ast::ReturnStmt& s, Span span) {
        if (s.value) {
            if (currentReturn_->isVoid()) {
                error(span, "this function does not return a value");
                check(*s.value, nullptr);
                return;
            }
            const Type* t = check(*s.value, currentReturn_);
            requireMatch(currentReturn_, t, s.value->span, "return value");
        } else if (!currentReturn_->isVoid()) {
            error(span, "return without a value in a function returning '" +
                            typeToString(currentReturn_) + "'");
        }
    }

    void checkAssign(const ast::AssignStmt& s) {
        const Type* tt = check(s.target, nullptr);
        if (!tt->isError()) {
            if (auto msg = lvalueError(s.target))
                error(s.target.span, *msg);
        }
        const Type* vt = check(s.value, tt->isError() ? nullptr : tt);
        if (tt->isError() || vt->isError())
            return;

        auto opName = [&] { return std::string(tokenKindName(s.op)); };
        switch (s.op) {
        case TokenKind::Assign:
            requireMatch(tt, vt, s.value.span, "assignment");
            break;
        case TokenKind::PlusEq:
        case TokenKind::MinusEq:
            if (tt->kind == Type::Kind::Pointer && isInteger(vt))
                break;
            if (isNumeric(tt) && tt == vt)
                break;
            error(s.opSpan, "operator '" + opName() + "' requires matching numeric operands, found '" +
                                typeToString(tt) + "' and '" + typeToString(vt) + "'");
            break;
        case TokenKind::StarEq:
        case TokenKind::SlashEq:
            if (!(isNumeric(tt) && tt == vt))
                error(s.opSpan, "operator '" + opName() +
                                    "' requires matching numeric operands, found '" +
                                    typeToString(tt) + "' and '" + typeToString(vt) + "'");
            break;
        case TokenKind::PercentEq:
        case TokenKind::AmpEq:
        case TokenKind::PipeEq:
        case TokenKind::TildeEq:
            if (!(isInteger(tt) && tt == vt))
                error(s.opSpan, "operator '" + opName() +
                                    "' requires matching integer operands, found '" +
                                    typeToString(tt) + "' and '" + typeToString(vt) + "'");
            break;
        case TokenKind::ShlEq:
        case TokenKind::ShrEq:
            if (!(isInteger(tt) && isInteger(vt)))
                error(s.opSpan, "operator '" + opName() + "' requires integer operands, found '" +
                                    typeToString(tt) + "' and '" + typeToString(vt) + "'");
            break;
        default:
            break;
        }
    }

    /// Returns an error message if the expression cannot be assigned through.
    std::optional<std::string> lvalueError(const ast::Expr& expr) {
        if (const auto* ident = std::get_if<ast::IdentExpr>(&expr.node)) {
            auto it = r_.identRefs.find(&expr);
            if (it == r_.identRefs.end())
                return std::nullopt; // resolution already failed; avoid cascades
            switch (it->second->kind) {
            case Symbol::Kind::Var:
            case Symbol::Kind::Param:
                return std::nullopt;
            case Symbol::Kind::Const:
                return "cannot assign to constant '" + ident->name + "'";
            case Symbol::Kind::Fn:
                return "cannot assign to a function";
            default:
                return "left side of assignment is not assignable";
            }
        }
        if (std::holds_alternative<ast::DerefExpr>(expr.node))
            return std::nullopt;
        if (const auto* index = std::get_if<ast::IndexExpr>(&expr.node)) {
            auto it = r_.exprTypes.find(index->base.get());
            if (it != r_.exprTypes.end() && (it->second->kind == Type::Kind::Pointer ||
                                             it->second->kind == Type::Kind::Slice))
                return std::nullopt;
            return lvalueError(*index->base);
        }
        if (const auto* field = std::get_if<ast::FieldExpr>(&expr.node)) {
            // Module-qualified names resolved to a symbol behave like idents.
            auto resolved = r_.identRefs.find(&expr);
            if (resolved != r_.identRefs.end()) {
                switch (resolved->second->kind) {
                case Symbol::Kind::Var:
                    return std::nullopt;
                case Symbol::Kind::Const:
                    return "cannot assign to constant '" + resolved->second->name + "'";
                case Symbol::Kind::Fn:
                    return "cannot assign to a function";
                default:
                    return "left side of assignment is not assignable";
                }
            }
            return lvalueError(*field->base);
        }
        return "left side of assignment is not assignable";
    }

    void checkMatch(const ast::MatchStmt& s, Span stmtSpan) {
        const Type* st = check(s.scrutinee, nullptr);
        bool isInt = isInteger(st);
        bool isChoice = st->kind == Type::Kind::Choice;
        if (!st->isError() && !isInt && !isChoice)
            error(s.scrutinee.span,
                  "match requires an integer or choice value, found '" + typeToString(st) + "'");

        bool hasWildcard = false;
        std::unordered_set<uint64_t> seenValues;
        std::unordered_set<std::string> seenCases;

        for (const ast::MatchArm& arm : s.arms) {
            pushScope();
            std::visit(
                Overloaded{
                    [&](const ast::WildcardPattern&) { hasWildcard = true; },
                    [&](const ast::IntPattern& p) {
                        if (isChoice)
                            error(arm.pattern.span, "pattern does not match the scrutinee type");
                        else if (isInt) {
                            if (!seenValues.insert(p.value).second)
                                error(arm.pattern.span, "duplicate match arm for value " +
                                                            std::to_string(p.value));
                            if (!intLitFits(p.value, st->prim))
                                error(arm.pattern.span, "integer literal does not fit in type '" +
                                                            typeToString(st) + "'");
                        }
                    },
                    [&](const ast::CasePattern& p) {
                        if (isInt) {
                            error(arm.pattern.span, "pattern does not match the scrutinee type");
                            return;
                        }
                        if (!isChoice)
                            return; // scrutinee already reported
                        const Type::Case* c = st->findCase(p.caseName);
                        if (!c) {
                            std::vector<std::string> caseNames;
                            for (const Type::Case& candidate : st->cases)
                                caseNames.push_back(candidate.name);
                            error(arm.pattern.span,
                                  withSuggestion("'" + p.caseName + "' is not a case of '" +
                                                     st->name + "'",
                                                 closestName(p.caseName, caseNames)));
                            return;
                        }
                        if (!seenCases.insert(p.caseName).second)
                            error(arm.pattern.span,
                                  "duplicate match arm for case '" + p.caseName + "'");
                        if (!p.binders.empty() && p.binders.size() != c->fields.size()) {
                            error(arm.pattern.span,
                                  "case '" + p.caseName + "' has " +
                                      std::to_string(c->fields.size()) +
                                      " payload field(s), but the pattern binds " +
                                      std::to_string(p.binders.size()));
                        }
                        // NOTE: binders have no per-name spans in the AST; the pattern
                        // span stands in. Their symbols are recorded for lowering.
                        std::vector<const Symbol*> binderSyms;
                        for (size_t i = 0; i < p.binders.size(); ++i) {
                            Symbol* bsym =
                                declare(Symbol::Kind::Var, p.binders[i], arm.pattern.span);
                            bsym->type = i < c->fields.size() ? c->fields[i].type
                                                              : ctx_.errorType();
                            binderSyms.push_back(bsym);
                        }
                        r_.patternBinders[&p] = std::move(binderSyms);
                    },
                },
                arm.pattern.node);
            for (const ast::Stmt& stmt : arm.body.stmts)
                checkStmt(stmt);
            popScope();
        }

        if (isChoice && !hasWildcard && seenCases.size() < st->cases.size())
            error(stmtSpan, "match on '" + st->name + "' does not cover all cases");
        if (isInt && !hasWildcard)
            error(stmtSpan, "match on integers requires a '_' arm");
    }

    // -----------------------------------------------------------------------
    // Return-path analysis
    // -----------------------------------------------------------------------

    bool blockAlwaysReturns(const ast::Block& block) {
        for (const ast::Stmt& stmt : block.stmts)
            if (stmtAlwaysReturns(stmt))
                return true;
        return false;
    }

    bool ifAlwaysReturns(const ast::IfStmt& s) {
        if (!s.elseBranch)
            return false;
        if (!blockAlwaysReturns(s.thenBlock))
            return false;
        return std::visit(
            Overloaded{
                [&](const ast::Block& b) { return blockAlwaysReturns(b); },
                [&](const std::unique_ptr<ast::IfStmt>& elif) { return ifAlwaysReturns(*elif); },
            },
            *s.elseBranch);
    }

    bool stmtAlwaysReturns(const ast::Stmt& stmt) {
        return std::visit(
            Overloaded{
                [&](const ast::ReturnStmt&) { return true; },
                [&](const ast::IfStmt& s) { return ifAlwaysReturns(s); },
                [&](const ast::MatchStmt& s) {
                    if (s.arms.empty())
                        return false;
                    for (const ast::MatchArm& arm : s.arms)
                        if (!blockAlwaysReturns(arm.body))
                            return false;
                    return true; // exhaustiveness enforced separately
                },
                [&](const auto&) { return false; },
            },
            stmt.node);
    }

    // -----------------------------------------------------------------------
    // Expression checking
    // -----------------------------------------------------------------------

    const Type* check(const ast::Expr& expr, const Type* expected) {
        const Type* t = std::visit(
            Overloaded{
                [&](const ast::IntLitExpr& e) { return checkIntLit(e, expr.span, expected); },
                [&](const ast::FloatLitExpr&) -> const Type* {
                    if (expected && isFloat(expected))
                        return expected;
                    return ctx_.prim(PrimKind::F64);
                },
                [&](const ast::StringLitExpr&) -> const Type* {
                    // A string literal is a `str` (slice of u8, D-0017). Like
                    // integer literals, it adapts: where a ^u8 is expected it
                    // becomes a NUL-terminated C string for FFI.
                    const Type* cstr = ctx_.pointerTo(ctx_.prim(PrimKind::U8));
                    if (expected == cstr)
                        return cstr;
                    return ctx_.sliceOf(ctx_.prim(PrimKind::U8));
                },
                [&](const ast::CharLitExpr& e) -> const Type* {
                    if (expected && isInteger(expected) &&
                        intLitFits(e.value, expected->prim))
                        return expected;
                    return ctx_.prim(PrimKind::U8);
                },
                [&](const ast::BoolLitExpr&) -> const Type* { return ctx_.boolType(); },
                [&](const ast::IdentExpr& e) { return checkIdent(e, expr, expected); },
                [&](const ast::UnaryExpr& e) { return checkUnary(e, expr.span, expected); },
                [&](const ast::BinaryExpr& e) { return checkBinary(e, expected); },
                [&](const ast::CallExpr& e) { return checkCall(e, expr.span); },
                [&](const ast::IndexExpr& e) { return checkIndex(e); },
                [&](const ast::FieldExpr& e) { return checkField(e, expr, expected); },
                [&](const ast::DerefExpr& e) -> const Type* {
                    const Type* t = check(*e.operand, nullptr);
                    if (t->isError())
                        return t;
                    if (t->kind != Type::Kind::Pointer) {
                        error(expr.span,
                              "cannot dereference a value of type '" + typeToString(t) + "'");
                        return ctx_.errorType();
                    }
                    return t->element;
                },
                [&](const ast::CastExpr& e) { return checkCast(e, expr.span); },
                [&](const ast::SizeOfExpr& e) -> const Type* {
                    // The measured type still has to resolve, but the result
                    // is a usize regardless; its *value* is target-dependent
                    // and is not known until the backend (D-0021).
                    const Type* measured = resolveType(*e.target);
                    if (measured->isError())
                        return ctx_.errorType();
                    return ctx_.prim(PrimKind::Usize);
                },
                [&](const ast::StructLitExpr& e) { return checkStructLit(e, expr.span); },
            },
            expr.node);
        return annotate(expr, t);
    }

    const Type* checkIntLit(const ast::IntLitExpr& e, Span span, const Type* expected) {
        if (expected && isInteger(expected)) {
            if (!intLitFits(e.value, expected->prim)) {
                error(span, "integer literal does not fit in type '" + typeToString(expected) +
                                "'");
                return expected;
            }
            return expected;
        }
        if (expected && isFloat(expected))
            return expected; // exact int literal in float context
        if (!intLitFits(e.value, PrimKind::I32)) {
            if (intLitFits(e.value, PrimKind::I64))
                return ctx_.prim(PrimKind::I64);
            return ctx_.prim(PrimKind::U64);
        }
        return ctx_.prim(PrimKind::I32);
    }

    const Type* checkIdent(const ast::IdentExpr& e, const ast::Expr& expr,
                           const Type* expected) {
        Symbol* sym = lookup(e.name);
        if (!sym) {
            error(expr.span,
                  withSuggestion("undeclared identifier '" + e.name + "'",
                                 suggestFor(e.name, [](const Symbol& candidate) {
                                     return candidate.kind != Symbol::Kind::TypeName;
                                 })));
            return ctx_.errorType();
        }
        r_.identRefs[&expr] = sym;
        if (sym->kind == Symbol::Kind::TypeName) {
            error(expr.span, "type '" + e.name + "' cannot be used as a value");
            return ctx_.errorType();
        }
        if (sym->kind == Symbol::Kind::Module) {
            error(expr.span, "module '" + e.name + "' cannot be used as a value");
            return ctx_.errorType();
        }
        if (sym->kind == Symbol::Kind::Const) {
            // Constants behave like literals: they adapt to the expected type.
            if (expected && isInteger(expected) && !sym->constIsFloat &&
                intLitFits(sym->constInt, expected->prim))
                return expected;
            if (expected && isFloat(expected))
                return expected;
        }
        return sym->type ? sym->type : ctx_.errorType();
    }

    const Type* checkUnary(const ast::UnaryExpr& e, Span span, const Type* expected) {
        switch (e.op) {
        case ast::UnaryOp::Neg: {
            // Negated integer literals get the magnitude-aware fit check (-128: i8).
            if (const auto* lit = std::get_if<ast::IntLitExpr>(&e.operand->node)) {
                if (expected && isSignedInteger(expected)) {
                    if (!negIntLitFits(lit->value, expected->prim))
                        error(span, "integer literal does not fit in type '" +
                                        typeToString(expected) + "'");
                    annotate(*e.operand, expected);
                    return expected;
                }
            }
            const Type* t = check(*e.operand, expected);
            if (t->isError())
                return t;
            if (!isSignedInteger(t) && !isFloat(t)) {
                error(span, "cannot negate a value of type '" + typeToString(t) + "'");
                return ctx_.errorType();
            }
            return t;
        }
        case ast::UnaryOp::Not: {
            const Type* t = check(*e.operand, ctx_.boolType());
            if (t->isError())
                return t;
            if (!isBool(t)) {
                error(span, "operator '!' requires 'bool', found '" + typeToString(t) + "'");
                return ctx_.errorType();
            }
            return t;
        }
        case ast::UnaryOp::BitNot: {
            const Type* t = check(*e.operand, expected);
            if (t->isError())
                return t;
            if (!isInteger(t)) {
                error(span, "operator '~' requires an integer, found '" + typeToString(t) + "'");
                return ctx_.errorType();
            }
            return t;
        }
        case ast::UnaryOp::AddrOf: {
            const Type* t = check(*e.operand, nullptr);
            if (t->isError())
                return t;
            if (lvalueError(*e.operand)) {
                error(span, "cannot take the address of this expression");
                return ctx_.errorType();
            }
            return ctx_.pointerTo(t);
        }
        }
        return ctx_.errorType();
    }

    const Type* checkBinary(const ast::BinaryExpr& e, const Type* expected) {
        using B = ast::BinaryOp;
        const bool arith = e.op == B::Add || e.op == B::Sub || e.op == B::Mul ||
                           e.op == B::Div || e.op == B::Rem;
        const bool cmp = e.op == B::Eq || e.op == B::Ne || e.op == B::Lt || e.op == B::Le ||
                         e.op == B::Gt || e.op == B::Ge;
        const bool logical = e.op == B::LogAnd || e.op == B::LogOr;
        const bool bitwise = e.op == B::BitAnd || e.op == B::BitOr || e.op == B::BitXor;
        const bool shift = e.op == B::Shl || e.op == B::Shr;

        const Type* propagate = (arith || bitwise || shift) ? expected : nullptr;
        if (logical)
            propagate = ctx_.boolType();

        const Type* lt;
        const Type* rt;
        if (isLiteralLike(*e.lhs) && !isLiteralLike(*e.rhs)) {
            rt = check(*e.rhs, propagate);
            lt = check(*e.lhs, isNumeric(rt) ? rt : propagate);
        } else {
            lt = check(*e.lhs, propagate);
            const Type* rhsExpected = propagate;
            if ((arith || bitwise || cmp) && isNumeric(lt))
                rhsExpected = lt;
            if (shift)
                rhsExpected = nullptr;
            if (arith && lt->kind == Type::Kind::Pointer)
                rhsExpected = nullptr;
            rt = check(*e.rhs, rhsExpected);
        }
        if (lt->isError() || rt->isError())
            return ctx_.errorType();

        switch (e.op) {
        case B::Add:
        case B::Sub:
            if (lt->kind == Type::Kind::Pointer && isInteger(rt))
                return lt;
            [[fallthrough]];
        case B::Mul:
        case B::Div:
            if (isNumeric(lt) && lt == rt)
                return lt;
            error(e.opSpan, "operator '" + binOpSpelling(e.op) +
                                "' requires matching numeric operands, found '" +
                                typeToString(lt) + "' and '" + typeToString(rt) + "'");
            return ctx_.errorType();
        case B::Rem:
            if (isInteger(lt) && lt == rt)
                return lt;
            error(e.opSpan, "operator '%' requires matching integer operands, found '" +
                                typeToString(lt) + "' and '" + typeToString(rt) + "'");
            return ctx_.errorType();
        case B::Eq:
        case B::Ne:
        case B::Lt:
        case B::Le:
        case B::Gt:
        case B::Ge: {
            if (lt != rt) {
                error(e.opSpan, "comparison requires matching operand types, found '" +
                                    typeToString(lt) + "' and '" + typeToString(rt) + "'");
                return ctx_.errorType();
            }
            bool eqOnly = e.op == B::Eq || e.op == B::Ne;
            if (isNumeric(lt) || lt->kind == Type::Kind::Pointer ||
                (eqOnly && isBool(lt)))
                return ctx_.boolType();
            error(e.opSpan, eqOnly ? "values of type '" + typeToString(lt) +
                                         "' cannot be compared"
                                   : "values of type '" + typeToString(lt) +
                                         "' cannot be ordered");
            return ctx_.errorType();
        }
        case B::LogAnd:
        case B::LogOr:
            if (isBool(lt) && isBool(rt))
                return ctx_.boolType();
            error(e.opSpan, "operator '" + binOpSpelling(e.op) +
                                "' requires 'bool' operands, found '" + typeToString(lt) +
                                "' and '" + typeToString(rt) + "'");
            return ctx_.errorType();
        case B::BitAnd:
        case B::BitOr:
        case B::BitXor:
            if (isInteger(lt) && lt == rt)
                return lt;
            error(e.opSpan, "operator '" + binOpSpelling(e.op) +
                                "' requires matching integer operands, found '" +
                                typeToString(lt) + "' and '" + typeToString(rt) + "'");
            return ctx_.errorType();
        case B::Shl:
        case B::Shr:
            if (isInteger(lt) && isInteger(rt))
                return lt;
            error(e.opSpan, "operator '" + binOpSpelling(e.op) +
                                "' requires integer operands, found '" + typeToString(lt) +
                                "' and '" + typeToString(rt) + "'");
            return ctx_.errorType();
        }
        return ctx_.errorType();
    }

    static std::string binOpSpelling(ast::BinaryOp op) {
        using B = ast::BinaryOp;
        switch (op) {
        case B::Add: return "+";
        case B::Sub: return "-";
        case B::Mul: return "*";
        case B::Div: return "/";
        case B::Rem: return "%";
        case B::Eq: return "==";
        case B::Ne: return "!=";
        case B::Lt: return "<";
        case B::Le: return "<=";
        case B::Gt: return ">";
        case B::Ge: return ">=";
        case B::LogAnd: return "&&";
        case B::LogOr: return "||";
        case B::BitAnd: return "&";
        case B::BitOr: return "|";
        case B::BitXor: return "~";
        case B::Shl: return "<<";
        case B::Shr: return ">>";
        }
        return "?";
    }

    /// `Choice.Case` spelled on a choice type name (D-0017 construction form).
    /// Returns the case, records the base ident's resolution for lowering, and
    /// leaves annotations poison-free. Null when this isn't a construction.
    struct CaseRef {
        const Type* choice;
        const Type::Case* c;
        uint32_t index;
    };
    /// Resolves an expression that names a type: `Shape` or `io.Shape`.
    /// Records identRefs (for lowering) without triggering "type used as
    /// value" errors. Null when the expression isn't a type name.
    Symbol* resolveTypeNameExpr(const ast::Expr& expr) {
        if (const auto* ident = std::get_if<ast::IdentExpr>(&expr.node)) {
            Symbol* sym = lookup(ident->name);
            if (sym && sym->kind == Symbol::Kind::TypeName) {
                r_.identRefs[&expr] = sym;
                annotate(expr, sym->type);
                return sym;
            }
            return nullptr;
        }
        if (const auto* field = std::get_if<ast::FieldExpr>(&expr.node)) {
            const auto* baseIdent = std::get_if<ast::IdentExpr>(&field->base->node);
            if (!baseIdent)
                return nullptr;
            Symbol* moduleSym = lookup(baseIdent->name);
            if (!moduleSym || moduleSym->kind != Symbol::Kind::Module)
                return nullptr;
            Symbol* member = moduleMember(moduleSym->moduleIndex, field->field);
            if (member && member->kind == Symbol::Kind::TypeName) {
                r_.identRefs[field->base.get()] = moduleSym;
                annotate(*field->base, ctx_.errorType());
                r_.identRefs[&expr] = member;
                annotate(expr, member->type);
                return member;
            }
            return nullptr;
        }
        return nullptr;
    }

    Symbol* moduleMember(uint32_t moduleIndex, const std::string& name) {
        auto it = moduleScopes_[moduleIndex].find(name);
        return it == moduleScopes_[moduleIndex].end() ? nullptr : it->second;
    }

    std::optional<CaseRef> caseConstructorOf(const ast::Expr& calleeOrField) {
        const auto* field = std::get_if<ast::FieldExpr>(&calleeOrField.node);
        if (!field)
            return std::nullopt;
        Symbol* sym = resolveTypeNameExpr(*field->base);
        if (!sym || !sym->type || sym->type->kind != Type::Kind::Choice)
            return std::nullopt;
        const Type::Case* c = sym->type->findCase(field->field);
        if (!c) {
            error(field->fieldSpan,
                  "'" + field->field + "' is not a case of '" + sym->type->name + "'");
            return CaseRef{sym->type, nullptr, 0};
        }
        auto index = static_cast<uint32_t>(c - sym->type->cases.data());
        return CaseRef{sym->type, c, index};
    }

    const Type* checkCall(const ast::CallExpr& e, Span span) {
        if (auto ref = caseConstructorOf(*e.callee)) {
            if (!ref->c) {
                for (const ast::Expr& arg : e.args)
                    check(arg, nullptr);
                return annotate(*e.callee, ctx_.errorType()), ctx_.errorType();
            }
            if (ref->c->fields.empty()) {
                error(span, "case '" + ref->c->name + "' has no payload; write '" +
                                ref->choice->name + "." + ref->c->name + "'");
            } else if (e.args.size() != ref->c->fields.size()) {
                error(span, "case '" + ref->c->name + "' expects " +
                                std::to_string(ref->c->fields.size()) + " argument(s), " +
                                std::to_string(e.args.size()) + " given");
            }
            std::vector<const Type*> paramTypes;
            for (const Type::Field& field : ref->c->fields)
                paramTypes.push_back(field.type);
            annotate(*e.callee, ctx_.fnType(paramTypes, ref->choice));
            for (size_t i = 0; i < e.args.size(); ++i) {
                const Type* want = i < ref->c->fields.size() ? ref->c->fields[i].type : nullptr;
                const Type* got = check(e.args[i], want);
                if (want)
                    requireMatch(want, got, e.args[i].span,
                                 "argument " + std::to_string(i + 1) + " to '" +
                                     ref->choice->name + "." + ref->c->name + "'");
            }
            return ref->choice;
        }

        const Type* callee = check(*e.callee, nullptr);
        if (callee->isError()) {
            for (const ast::Expr& arg : e.args)
                check(arg, nullptr);
            return ctx_.errorType();
        }
        if (callee->kind != Type::Kind::Fn) {
            error(span, "cannot call a value of type '" + typeToString(callee) + "'");
            for (const ast::Expr& arg : e.args)
                check(arg, nullptr);
            return ctx_.errorType();
        }
        std::string fnName;
        if (const auto* ident = std::get_if<ast::IdentExpr>(&e.callee->node))
            fnName = ident->name;

        if (e.args.size() != callee->fnParams.size()) {
            std::string head = fnName.empty() ? "function takes "
                                              : "function '" + fnName + "' takes ";
            error(span, head + std::to_string(callee->fnParams.size()) + " argument(s), " +
                            std::to_string(e.args.size()) + " given");
        }
        // The parameter's own declaration explains where the expectation came
        // from, which is usually the thing the reader wants to see next.
        const ast::FnDecl* calleeDecl = nullptr;
        if (const auto* ident = std::get_if<ast::IdentExpr>(&e.callee->node)) {
            (void)ident;
            auto resolved = r_.identRefs.find(e.callee.get());
            if (resolved != r_.identRefs.end())
                calleeDecl = resolved->second->fnDecl;
        }

        for (size_t i = 0; i < e.args.size(); ++i) {
            const Type* want =
                i < callee->fnParams.size() ? callee->fnParams[i] : nullptr;
            const Type* got = check(e.args[i], want);
            if (want) {
                std::string what = "argument " + std::to_string(i + 1) +
                                   (fnName.empty() ? "" : " to '" + fnName + "'");
                if (auto diag = requireMatch(want, got, e.args[i].span, what)) {
                    if (calleeDecl && i < calleeDecl->params.size())
                        diag->note(calleeDecl->params[i].nameSpan, "parameter declared here");
                }
            }
        }
        return callee->fnReturn;
    }

    const Type* checkIndex(const ast::IndexExpr& e) {
        const Type* base = check(*e.base, nullptr);
        const Type* idx = check(*e.index, ctx_.prim(PrimKind::Usize));
        if (!idx->isError() && !isInteger(idx))
            error(e.index->span, "index must be an integer, found '" + typeToString(idx) + "'");
        if (base->isError())
            return base;
        if (base->kind == Type::Kind::Array || base->kind == Type::Kind::Slice ||
            base->kind == Type::Kind::Pointer)
            return base->element;
        error(e.base->span, "cannot index a value of type '" + typeToString(base) + "'");
        return ctx_.errorType();
    }

    const Type* checkField(const ast::FieldExpr& e, const ast::Expr& expr,
                           const Type* expected) {
        if (auto ref = caseConstructorOf(expr)) {
            if (!ref->c)
                return ctx_.errorType();
            if (!ref->c->fields.empty()) {
                error(e.fieldSpan, "case '" + ref->c->name + "' takes a payload; construct it "
                                   "with '" +
                                       ref->choice->name + "." + ref->c->name + "(...)'");
                return ctx_.errorType();
            }
            return ref->choice;
        }

        // Module member access: io.print(...), io.MAX, io.SomeType.
        if (const auto* baseIdent = std::get_if<ast::IdentExpr>(&e.base->node)) {
            Symbol* moduleSym = lookup(baseIdent->name);
            if (moduleSym && moduleSym->kind == Symbol::Kind::Module) {
                r_.identRefs[e.base.get()] = moduleSym;
                annotate(*e.base, ctx_.errorType());
                Symbol* member = moduleMember(moduleSym->moduleIndex, e.field);
                if (!member) {
                    error(e.fieldSpan, "module '" + baseIdent->name + "' has no member '" +
                                           e.field + "'");
                    return ctx_.errorType();
                }
                r_.identRefs[&expr] = member;
                if (member->kind == Symbol::Kind::TypeName) {
                    error(e.fieldSpan, "type '" + baseIdent->name + "." + e.field +
                                           "' cannot be used as a value");
                    return ctx_.errorType();
                }
                // A module-qualified constant is still a constant, so it
                // adapts to the expected type exactly as an unqualified one
                // does (D-0012). Without this, `io.LIMIT == someU32` fails
                // for no reason the reader can see.
                if (member->kind == Symbol::Kind::Const && expected) {
                    if (isInteger(expected) && !member->constIsFloat &&
                        intLitFits(member->constInt, expected->prim))
                        return expected;
                    if (isFloat(expected))
                        return expected;
                }
                return member->type ? member->type : ctx_.errorType();
            }
        }

        const Type* base = check(*e.base, nullptr);
        if (base->isError())
            return base;
        if (base->kind == Type::Kind::Slice) {
            // Slice headers expose their two members directly: writable, so a
            // slice can be assembled by hand (s.ptr = p; s.len = n).
            if (e.field == "ptr")
                return ctx_.pointerTo(base->element);
            if (e.field == "len")
                return ctx_.prim(PrimKind::Usize);
            error(e.fieldSpan, "type '" + typeToString(base) + "' has only '.ptr' and '.len'");
            return ctx_.errorType();
        }
        if (base->kind != Type::Kind::Struct) {
            error(e.fieldSpan,
                  "member access requires a struct, found '" + typeToString(base) + "'");
            return ctx_.errorType();
        }
        const Type::Field* field = base->findField(e.field);
        if (!field) {
            std::vector<std::string> fieldNames;
            for (const Type::Field& candidate : base->fields)
                fieldNames.push_back(candidate.name);
            auto diag =
                error(e.fieldSpan,
                      withSuggestion("type '" + base->name + "' has no field '" + e.field + "'",
                                     closestName(e.field, fieldNames)));
            if (base->structDecl)
                diag.note(base->structDecl->nameSpan, "'" + base->name + "' declared here");
            return ctx_.errorType();
        }
        return field->type;
    }

    const Type* checkCast(const ast::CastExpr& e, Span span) {
        const Type* target = resolveType(*e.target);
        const Type* from = check(*e.value, nullptr);
        if (target->isError() || from->isError())
            return ctx_.errorType();
        if (castOK(target, from))
            return target;
        error(span, "invalid cast from '" + typeToString(from) + "' to '" +
                        typeToString(target) + "'");
        return ctx_.errorType();
    }

    bool castOK(const Type* to, const Type* from) {
        if (to == from)
            return true;
        if (isNumeric(to) && (isNumeric(from) || isBool(from)))
            return true;
        if (to->kind == Type::Kind::Pointer && from->kind == Type::Kind::Pointer)
            return true;
        bool toPtrSize = to->kind == Type::Kind::Prim &&
                         (to->prim == PrimKind::Usize || to->prim == PrimKind::Isize);
        bool fromPtrSize = from->kind == Type::Kind::Prim &&
                           (from->prim == PrimKind::Usize || from->prim == PrimKind::Isize);
        if (to->kind == Type::Kind::Pointer && fromPtrSize)
            return true;
        if (toPtrSize && from->kind == Type::Kind::Pointer)
            return true;
        return false;
    }

    const Type* checkStructLit(const ast::StructLitExpr& e, Span span) {
        Symbol* sym = lookup(e.typeName);
        if (!sym) {
            error(e.typeSpan, "unknown type '" + e.typeName + "'");
            for (const ast::StructLitField& f : e.fields)
                check(*f.value, nullptr);
            return ctx_.errorType();
        }
        if (sym->kind != Symbol::Kind::TypeName || sym->type->kind != Type::Kind::Struct) {
            error(e.typeSpan, "'" + e.typeName + "' is not a struct type");
            for (const ast::StructLitField& f : e.fields)
                check(*f.value, nullptr);
            return ctx_.errorType();
        }
        const Type* type = sym->type;
        std::unordered_set<std::string> seen;
        for (const ast::StructLitField& f : e.fields) {
            if (!seen.insert(f.name).second)
                error(f.nameSpan, "duplicate field '" + f.name + "' in struct literal");
            const Type::Field* field = type->findField(f.name);
            if (!field) {
                std::vector<std::string> fieldNames;
                for (const Type::Field& candidate : type->fields)
                    fieldNames.push_back(candidate.name);
                error(f.nameSpan,
                      withSuggestion("unknown field '" + f.name + "' in struct literal of '" +
                                         type->name + "'",
                                     closestName(f.name, fieldNames)));
                check(*f.value, nullptr);
                continue;
            }
            const Type* got = check(*f.value, field->type);
            requireMatch(field->type, got, f.value->span, "field '" + f.name + "'");
        }
        (void)span;
        return type; // unmentioned fields are zero-initialized (D-0007)
    }
};

} // namespace

Sema::Sema(const SourceManager& sm, DiagnosticEngine& diags) : sm_(sm), diags_(diags) {}

SemaResult Sema::analyze(const ast::SourceFile& file) { return analyzeProgram({&file}); }

SemaResult Sema::analyzeProgram(const std::vector<const ast::SourceFile*>& files) {
    (void)sm_;
    SemaResult result;
    Checker checker(diags_, result);
    checker.run(files);
    return result;
}

} // namespace anvil::sema
