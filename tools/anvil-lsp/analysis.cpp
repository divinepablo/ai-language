#include "analysis.hpp"

#include "keywords.hpp"
#include "manifest.hpp"

#include "anvil/lexer/lexer.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <system_error>
#include <utility>

namespace anvil::lsp {

namespace fs = std::filesystem;
using sema::Symbol;
using sema::Type;

namespace {

template <class... Ts> struct Overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts> Overloaded(Ts...) -> Overloaded<Ts...>;

bool isWordChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

std::string trimmed(std::string_view text) {
    size_t begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string_view::npos)
        return {};
    return std::string(text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1));
}

std::string typeName(const Type* type) {
    return type ? sema::typeToString(type) : "<error>";
}

/// Directories the project adds to the module search, so the editor resolves imports
/// exactly as `anvil build` does.
std::vector<fs::path> projectDirs(const fs::path& file) {
    std::vector<fs::path> dirs;
    std::string ignored; // a broken manifest is reported by `anvil`, not here
    if (auto manifestPath = tool::findManifest(file.parent_path()))
        if (auto manifest = tool::loadManifest(*manifestPath, ignored)) {
            dirs.push_back(manifest->sourceDir());
            tool::dependencyDirs(*manifest, dirs, ignored);
        }
    return dirs;
}

/// Without a manifest, 'module a.b' in x/a/b.anv says that modules start at x.
std::optional<fs::path> impliedRoot(const fs::path& file, std::string_view text) {
    SourceManager sources;
    DiagnosticEngine ignored(sources);
    Lexer lexer(sources, sources.addFile("", std::string(text)), ignored);
    Token token = lexer.next();
    while (token.is(TokenKind::Terminator))
        token = lexer.next();
    if (!token.is(TokenKind::KwModule))
        return std::nullopt;
    fs::path root = file.parent_path();
    while ((token = lexer.next()).is(TokenKind::Identifier) &&
           (token = lexer.next()).is(TokenKind::Dot))
        root = root.parent_path();
    return root;
}

} // namespace

// ---------------------------------------------------------------------------
// Occurrences: every name in the file, with what it refers to
// ---------------------------------------------------------------------------

class Indexer {
  public:
    explicit Indexer(Analysis& a) : a_(a) {}

    void file(const ast::SourceFile& file) {
        for (const ast::UseDecl& use : file.uses)
            useDecl(use);
        for (const ast::Decl& decl : file.decls)
            declaration(decl);
        std::sort(
            a_.occurrences_.begin(), a_.occurrences_.end(),
            [](const Occurrence& x, const Occurrence& y) { return x.span.begin < y.span.begin; });
    }

  private:
    void add(Span span, Span definition, std::string text) {
        if (span.isValid() && span.length() > 0)
            a_.occurrences_.push_back({span, definition, std::move(text)});
    }

    void add(Span span, const Symbol* symbol) {
        if (symbol)
            add(span, a_.definitionOf(*symbol), a_.describe(*symbol));
    }

    void addField(Span span, const Type::Field& field) {
        add(span, field.span, field.name + ": " + typeName(field.type));
    }

    void addCase(Span span, const Type::Case& c) {
        std::string payload;
        for (const Type::Field& field : c.fields)
            payload += (payload.empty() ? "" : ", ") + field.name + ": " + typeName(field.type);
        add(span, c.span, payload.empty() ? c.name : c.name + "(" + payload + ")");
    }

    const Type* typeOf(const ast::Expr& expr) const {
        auto it = a_.sema_.exprTypes.find(&expr);
        return it == a_.sema_.exprTypes.end() ? nullptr : it->second;
    }

    const Symbol* symbolOf(const ast::Expr& expr) const {
        auto it = a_.sema_.identRefs.find(&expr);
        return it == a_.sema_.identRefs.end() ? nullptr : it->second;
    }

    const Symbol* declared(const void* node) const {
        auto it = a_.sema_.declSymbols.find(node);
        return it == a_.sema_.declSymbols.end() ? nullptr : it->second;
    }

    void useDecl(const ast::UseDecl& use) {
        for (const auto& symbol : a_.sema_.symbols)
            if (symbol->kind == Symbol::Kind::Module && symbol->span == use.span)
                add(use.span, symbol.get());
    }

    void namedType(Span span, const Type* type) {
        if (!type)
            return;
        if (type->structDecl)
            add(span, type->structDecl->nameSpan, structText(*type));
        else if (type->choiceDecl)
            add(span, type->choiceDecl->nameSpan, structText(*type));
        else if (!type->isError())
            add(span, {}, typeName(type));
    }

    std::string structText(const Type& type) const {
        for (const auto& symbol : a_.sema_.symbols)
            if (symbol->kind == Symbol::Kind::TypeName && symbol->type == &type)
                return a_.describe(*symbol);
        return type.name;
    }

    void type(const ast::TypeExpr& expr) {
        std::visit(Overloaded{
                       [&](const ast::PrimitiveType&) {},
                       [&](const ast::NamedType& t) {
                           Span span = expr.span;
                           if (!t.qualifier.empty()) {
                               span.end = span.begin + uint32_t(t.qualifier.size());
                               for (const auto& symbol : a_.sema_.symbols)
                                   if (symbol->kind == Symbol::Kind::Module &&
                                       symbol->span.file == a_.root_ && symbol->name == t.qualifier)
                                       add(span, symbol.get());
                               span = expr.span;
                               span.begin = span.end - uint32_t(t.name.size());
                           }
                           auto it = a_.sema_.typeRefs.find(&expr);
                           if (it != a_.sema_.typeRefs.end())
                               namedType(span, it->second);
                       },
                       [&](const ast::PointerType& t) { type(*t.pointee); },
                       [&](const ast::ArrayType& t) {
                           expression(*t.size);
                           type(*t.element);
                       },
                       [&](const ast::SliceType& t) { type(*t.element); },
                       [&](const ast::FnType& t) {
                           for (const ast::TypeExpr& param : t.params)
                               type(param);
                           if (t.returnType)
                               type(*t.returnType);
                       },
                   },
                   expr.node);
    }

    void expression(const ast::Expr& expr) {
        std::visit(Overloaded{
                       [&](const ast::IntLitExpr&) { literal(expr); },
                       [&](const ast::FloatLitExpr&) { literal(expr); },
                       [&](const ast::StringLitExpr&) { literal(expr); },
                       [&](const ast::CharLitExpr&) { literal(expr); },
                       [&](const ast::BoolLitExpr&) {},
                       [&](const ast::IdentExpr&) { add(expr.span, symbolOf(expr)); },
                       [&](const ast::UnaryExpr& e) { expression(*e.operand); },
                       [&](const ast::BinaryExpr& e) {
                           expression(*e.lhs);
                           expression(*e.rhs);
                       },
                       [&](const ast::CallExpr& e) {
                           expression(*e.callee);
                           for (const ast::Expr& arg : e.args)
                               expression(arg);
                       },
                       [&](const ast::IndexExpr& e) {
                           expression(*e.base);
                           expression(*e.index);
                       },
                       [&](const ast::FieldExpr& e) { member(expr, e); },
                       [&](const ast::DerefExpr& e) { expression(*e.operand); },
                       [&](const ast::CastExpr& e) {
                           type(*e.target);
                           expression(*e.value);
                       },
                       [&](const ast::SizeOfExpr& e) { type(*e.target); },
                       [&](const ast::StructLitExpr& e) {
                           const Type* t = typeOf(expr);
                           bool known = t && t->structDecl;
                           if (known)
                               namedType(e.typeSpan, t);
                           for (const ast::StructLitField& field : e.fields) {
                               if (const Type::Field* f =
                                       known ? t->findField(field.name) : nullptr)
                                   addField(field.nameSpan, *f);
                               expression(*field.value);
                           }
                       },
                   },
                   expr.node);
    }

    /// The type an untyped-looking literal ended up with.
    void literal(const ast::Expr& expr) {
        const Type* t = typeOf(expr);
        if (t && !t->isError())
            add(expr.span, {}, typeName(t));
    }

    void member(const ast::Expr& expr, const ast::FieldExpr& e) {
        expression(*e.base);
        if (const Symbol* symbol = symbolOf(expr)) { // io.println
            add(e.fieldSpan, symbol);
            return;
        }
        const Type* base = typeOf(*e.base);
        const Symbol* baseSymbol = symbolOf(*e.base);
        if (baseSymbol && baseSymbol->kind == Symbol::Kind::TypeName) { // Shape.Circle
            if (const Type::Case* c =
                    baseSymbol->type ? baseSymbol->type->findCase(e.field) : nullptr)
                addCase(e.fieldSpan, *c);
        } else if (const Type::Field* field = base ? base->findField(e.field) : nullptr) {
            addField(e.fieldSpan, *field);
        } else if (const Type* t = typeOf(expr); t && !t->isError()) { // .ptr and .len
            add(e.fieldSpan, {}, e.field + ": " + typeName(t));
        }
    }

    void variable(const ast::VarDecl& decl) {
        add(decl.nameSpan, declared(&decl));
        if (decl.type)
            type(*decl.type);
        if (decl.init)
            expression(*decl.init);
    }

    void block(const ast::Block& body) {
        for (const ast::Stmt& stmt : body.stmts)
            statement(stmt);
    }

    void ifStatement(const ast::IfStmt& s) {
        expression(s.cond);
        block(s.thenBlock);
        if (s.elseBranch)
            std::visit(Overloaded{
                           [&](const ast::Block& b) { block(b); },
                           [&](const std::unique_ptr<ast::IfStmt>& next) { ifStatement(*next); },
                       },
                       *s.elseBranch);
    }

    void pattern(const ast::Pattern& p, const Type* scrutinee) {
        const auto* c = std::get_if<ast::CasePattern>(&p.node);
        if (!c)
            return;
        if (const Type::Case* info = scrutinee ? scrutinee->findCase(c->caseName) : nullptr)
            addCase(c->caseSpan, *info);
        auto it = a_.sema_.patternBinders.find(c);
        if (it == a_.sema_.patternBinders.end())
            return;
        for (const Symbol* symbol : it->second)
            add(a_.definitionOf(*symbol), symbol);
    }

    void statement(const ast::Stmt& stmt) {
        std::visit(Overloaded{
                       [&](const ast::ExprStmt& s) { expression(s.expr); },
                       [&](const ast::VarDeclStmt& s) { variable(s.decl); },
                       [&](const ast::AssignStmt& s) {
                           expression(s.target);
                           expression(s.value);
                       },
                       [&](const ast::ReturnStmt& s) {
                           if (s.value)
                               expression(*s.value);
                       },
                       [&](const ast::IfStmt& s) { ifStatement(s); },
                       [&](const ast::WhileStmt& s) {
                           expression(s.cond);
                           block(s.body);
                       },
                       [&](const ast::ForStmt& s) {
                           add(s.varSpan, declared(&s));
                           expression(s.rangeBegin);
                           expression(s.rangeEnd);
                           block(s.body);
                       },
                       [&](const ast::BreakStmt&) {},
                       [&](const ast::ContinueStmt&) {},
                       [&](const ast::MatchStmt& s) {
                           expression(s.scrutinee);
                           for (const ast::MatchArm& arm : s.arms) {
                               pattern(arm.pattern, typeOf(s.scrutinee));
                               block(arm.body);
                           }
                       },
                   },
                   stmt.node);
    }

    void fields(const std::vector<ast::FieldDef>& defs) {
        for (const ast::FieldDef& field : defs) {
            add(field.nameSpan, field.nameSpan,
                field.name + ": " + std::string(a_.sources_.text(field.type.span)));
            type(field.type);
        }
    }

    void declaration(const ast::Decl& decl) {
        std::visit(Overloaded{
                       [&](const ast::FnDecl& fn) {
                           add(fn.nameSpan, declared(&fn));
                           for (const ast::Param& param : fn.params) {
                               add(param.nameSpan, declared(&param));
                               type(param.type);
                           }
                           if (fn.returnType)
                               type(*fn.returnType);
                           if (fn.body)
                               block(*fn.body);
                       },
                       [&](const ast::StructDecl& s) {
                           add(s.nameSpan, s.nameSpan, std::string(a_.sources_.text(decl.span)));
                           fields(s.fields);
                       },
                       [&](const ast::ChoiceDecl& c) {
                           add(c.nameSpan, c.nameSpan, std::string(a_.sources_.text(decl.span)));
                           for (const ast::ChoiceCase& one : c.cases) {
                               add(one.nameSpan, one.nameSpan, one.name);
                               fields(one.fields);
                           }
                       },
                       [&](const ast::ConstDecl& c) {
                           add(c.nameSpan, declared(&c));
                           expression(c.value);
                       },
                       [&](const ast::GlobalDecl& g) { variable(g.decl); },
                   },
                   decl.node);
    }

    Analysis& a_;
};

// ---------------------------------------------------------------------------
// Analysis
// ---------------------------------------------------------------------------

Analysis::Analysis(const fs::path& path, std::string text, const Overlay& overlay)
    : diags_(sources_), dir_(path.parent_path()) {
    ModuleLoader::Options options;
    options.extraDirs = projectDirs(path);
    if (auto root = impliedRoot(path, text))
        options.extraDirs.push_back(*root);
    bool first = true;
    options.overlay = [&, text = std::move(text)](const fs::path& file) {
        if (std::exchange(first, false)) // the root is always loaded first
            return std::optional<std::string>(text);
        return overlay ? overlay(file) : std::nullopt;
    };
    loader_ = std::make_unique<ModuleLoader>(sources_, diags_, std::move(options));

    bool loaded = loader_->load(path.string(), files_);
    root_ = loader_->fileIds().front();

    // The compiler stops at syntax errors. Here the rest of the file is still checked,
    // for hover and completion, but what that reports is not shown.
    DiagnosticEngine unreported(sources_);
    std::vector<const ast::SourceFile*> program;
    for (const ast::SourceFile& file : files_)
        program.push_back(&file);
    sema_ = sema::Sema(sources_, loaded ? diags_ : unreported).analyzeProgram(program);
    Indexer(*this).file(files_[0]);
}

const ast::UseDecl* Analysis::importOf(FileID file) const {
    size_t index = 0;
    while (index < files_.size() && loader_->fileIds()[index] != file)
        ++index;
    if (index == 0 || index >= files_.size() || files_[0].uses.empty())
        return nullptr;
    // Directly, or else through some import; modules are loaded depth first, so that is
    // the last direct import loaded before it.
    const ast::UseDecl* best = nullptr;
    size_t bestIndex = 0;
    for (const ast::UseDecl& use : files_[0].uses)
        for (size_t i = 1; i <= index; ++i)
            if (files_[i].moduleName == use.path && i > bestIndex) {
                best = &use;
                bestIndex = i;
            }
    return best;
}

Span Analysis::definitionOf(const Symbol& symbol) const {
    if (symbol.kind == Symbol::Kind::Module && symbol.moduleIndex < files_.size()) {
        Span header = files_[symbol.moduleIndex].moduleSpan;
        return header.isValid() ? header : Span{loader_->fileIds()[symbol.moduleIndex], 0, 0};
    }
    // A pattern's binders share the pattern's span; find the name inside it.
    std::string_view text = symbol.span.isValid() ? sources_.text(symbol.span) : "";
    if (symbol.kind == Symbol::Kind::Var && text.size() > symbol.name.size()) {
        size_t at = text.find('(');
        while (at != std::string_view::npos &&
               (at = text.find(symbol.name, at + 1)) != std::string_view::npos) {
            size_t end = at + symbol.name.size();
            if (!isWordChar(text[at - 1]) && (end == text.size() || !isWordChar(text[end])))
                return {symbol.span.file, symbol.span.begin + uint32_t(at),
                        symbol.span.begin + uint32_t(end)};
        }
    }
    return symbol.span;
}

std::string Analysis::describe(const Symbol& symbol) const {
    auto source = [&](uint32_t end) {
        return trimmed(sources_.text({symbol.span.file, symbol.span.begin, end}));
    };
    switch (symbol.kind) {
    case Symbol::Kind::Fn:
        if (symbol.fnDecl && symbol.fnDecl->body)
            return source(symbol.fnDecl->body->span.begin);
        break;
    case Symbol::Kind::Module:
        if (symbol.moduleIndex < files_.size())
            return "module " + joinModulePath(files_[symbol.moduleIndex].moduleName);
        break;
    case Symbol::Kind::Var:
    case Symbol::Kind::Param:
        return symbol.name + ": " + typeName(symbol.type);
    default:
        break;
    }
    // Everything else is best shown exactly as it was written.
    for (const ast::SourceFile& file : files_)
        for (const ast::Decl& decl : file.decls)
            if (decl.span.file == symbol.span.file && decl.span.begin <= symbol.span.begin &&
                symbol.span.end <= decl.span.end) {
                std::string text = source(decl.span.end);
                if (symbol.kind == Symbol::Kind::Const)
                    text += "  # " + typeName(symbol.type);
                return text;
            }
    return symbol.type ? symbol.name + ": " + typeName(symbol.type) : symbol.name;
}

std::string Analysis::docComment(Span span) const {
    if (!span.isValid())
        return {};
    uint32_t line = sources_.lineCol(span.file, span.begin).line;
    std::vector<std::string> lines;
    while (--line > 0) {
        std::string text = trimmed(sources_.lineText(span.file, line));
        if (text.empty() || text[0] != '#')
            break;
        text.erase(0, text.size() > 1 && text[1] == ' ' ? 2 : 1);
        lines.push_back(std::move(text));
    }
    std::string out;
    for (auto it = lines.rbegin(); it != lines.rend(); ++it)
        out += (out.empty() ? "" : "\n") + *it;
    return out;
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
        std::string doc = docComment(found->definition);
        return doc.empty() ? out : out + "\n\n" + doc;
    }
    std::string_view text = sources_.contents(root_);
    size_t begin = std::min<size_t>(offset, text.size()), end = begin;
    while (begin > 0 && isWordChar(text[begin - 1]))
        --begin;
    while (end < text.size() && isWordChar(text[end]))
        ++end;
    // Only keywords are left, unless this is a comment or a string.
    auto kind = keywordKind(text.substr(begin, end - begin));
    if (!kind)
        return {};
    DiagnosticEngine ignored(sources_);
    Lexer lexer(sources_, root_, ignored);
    for (Token token = lexer.next(); !token.is(TokenKind::Eof); token = lexer.next())
        if (token.span.begin == begin && token.is(*kind))
            for (const KeywordDoc& entry : keywordDocs())
                if (entry.kind == *kind)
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

} // namespace

std::vector<Completion> Analysis::complete(const fs::path& path, const std::string& text,
                                           uint32_t offset, const Overlay& overlay) {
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
        return Analysis(path, text, overlay).modulePaths(trimmed(start.substr(3)));

    std::string patched = text.substr(0, begin) + Marker + text.substr(end);
    bool isMember = begin > line && text[begin - 1] == '.';
    if (!isMember)
        return Analysis(path, patched, overlay).namesInScope(uint32_t(begin));

    std::vector<Completion> found = Analysis(path, patched, overlay).members(Marker);
    if (found.empty()) {
        // The line around the cursor did not parse. Put the expression in question on a
        // line of its own, and keep the block this line opens or closes.
        size_t lineEnd = std::min(text.find('\n', end), text.size());
        size_t start = chainStart(text, begin - 1);
        std::string rest = trimmed(std::string_view(text).substr(end, lineEnd - end));
        std::string alone = trimmed(before).rfind('}', 0) == 0 ? "} \n" : "";
        alone += text.substr(start, begin - start) + Marker + "\n";
        if (!rest.empty() && rest.back() == '{')
            alone += "if true {";
        found = Analysis(path, text.substr(0, line) + alone + text.substr(lineEnd), overlay)
                    .members(Marker);
    }
    return found;
}

Completion Analysis::completionFor(const Symbol& symbol) const {
    Completion item{symbol.name, Completion::Variable, describe(symbol), {}};
    switch (symbol.kind) {
    case Symbol::Kind::Fn:
        item.kind = Completion::Function;
        break;
    case Symbol::Kind::Const:
        item.kind = Completion::Constant;
        break;
    case Symbol::Kind::TypeName:
        item.kind = Completion::Struct;
        break;
    case Symbol::Kind::Module:
        item.kind = Completion::Module;
        break;
    default:
        break;
    }
    item.detail = item.detail.substr(0, item.detail.find('\n'));
    if (symbol.kind != Symbol::Kind::Var && symbol.kind != Symbol::Kind::Param)
        item.doc = docComment(definitionOf(symbol));
    return item;
}

/// What can follow the '.' in front of the marker.
std::vector<Completion> Analysis::members(const std::string& marker) const {
    // Which module, choice or value the marker is a member of. Every checked expression
    // is a key of exprTypes, so there is no need to walk the tree again.
    std::vector<Completion> out;
    const Symbol* owner = nullptr;
    const Type* type = nullptr;
    for (const auto& [expr, exprType] : sema_.exprTypes) {
        const auto* field = std::get_if<ast::FieldExpr>(&expr->node);
        if (!field || field->field != marker)
            continue;
        if (auto it = sema_.identRefs.find(field->base.get()); it != sema_.identRefs.end())
            owner = it->second;
        if (auto it = sema_.exprTypes.find(field->base.get()); it != sema_.exprTypes.end())
            type = it->second;
    }
    for (const auto& [expr, ignored] : sema_.typeRefs)
        if (const auto* named = std::get_if<ast::NamedType>(&expr->node))
            if (named->name == marker)
                for (const auto& symbol : sema_.symbols)
                    if (symbol->kind == Symbol::Kind::Module && symbol->span.file == root_ &&
                        symbol->name == named->qualifier)
                        owner = symbol.get();

    if (owner && owner->kind == Symbol::Kind::Module) {
        FileID file = loader_->fileIds()[owner->moduleIndex];
        for (const auto& symbol : sema_.symbols)
            if (symbol->span.file == file &&
                (symbol->isGlobal || symbol->kind == Symbol::Kind::TypeName))
                out.push_back(completionFor(*symbol));
        return out;
    }
    if (owner && owner->kind == Symbol::Kind::TypeName && owner->type) {
        for (const Type::Case& c : owner->type->cases)
            out.push_back({c.name, Completion::EnumMember, owner->type->name, docComment(c.span)});
        return out;
    }
    if (!type)
        return out;
    bool needsDeref = type->kind == Type::Kind::Pointer;
    if (needsDeref)
        type = type->element;
    for (const Type::Field& field : type->fields)
        out.push_back({field.name, Completion::Field, typeName(field.type), docComment(field.span),
                       needsDeref});
    if (type->kind == Type::Kind::Slice) {
        out.push_back({"len", Completion::Field, "usize", "", needsDeref});
        out.push_back({"ptr", Completion::Field, "^" + typeName(type->element), "", needsDeref});
    }
    return out;
}

namespace {

/// Collects the variables a statement at `offset` can see, following sema's scopes.
struct ScopeWalk {
    uint32_t offset;
    std::vector<const void*> variables{};
    std::vector<const ast::CasePattern*> patterns{};

    bool inside(Span span) const { return span.begin <= offset && offset <= span.end; }

    void block(const ast::Block& body) {
        if (!inside(body.span))
            return;
        for (const ast::Stmt& stmt : body.stmts) {
            if (stmt.span.begin > offset)
                break;
            statement(stmt);
        }
    }

    void ifStatement(const ast::IfStmt& s) {
        block(s.thenBlock);
        if (!s.elseBranch)
            return;
        if (const auto* last = std::get_if<ast::Block>(&*s.elseBranch))
            block(*last);
        else
            ifStatement(*std::get<std::unique_ptr<ast::IfStmt>>(*s.elseBranch));
    }

    void statement(const ast::Stmt& stmt) {
        if (const auto* s = std::get_if<ast::VarDeclStmt>(&stmt.node)) {
            if (stmt.span.end < offset)
                variables.push_back(&s->decl);
        } else if (const auto* s = std::get_if<ast::IfStmt>(&stmt.node)) {
            ifStatement(*s);
        } else if (const auto* s = std::get_if<ast::WhileStmt>(&stmt.node)) {
            block(s->body);
        } else if (const auto* s = std::get_if<ast::ForStmt>(&stmt.node)) {
            if (inside(s->body.span))
                variables.push_back(s);
            block(s->body);
        } else if (const auto* s = std::get_if<ast::MatchStmt>(&stmt.node)) {
            for (const ast::MatchArm& arm : s->arms) {
                if (inside(arm.body.span))
                    if (const auto* p = std::get_if<ast::CasePattern>(&arm.pattern.node))
                        patterns.push_back(p);
                block(arm.body);
            }
        }
    }
};

} // namespace

std::vector<Completion> Analysis::namesInScope(uint32_t offset) const {
    ScopeWalk walk{offset};
    for (const ast::Decl& decl : files_[0].decls)
        if (const auto* fn = std::get_if<ast::FnDecl>(&decl.node))
            if (fn->body && walk.inside(fn->body->span)) {
                for (const ast::Param& param : fn->params)
                    walk.variables.push_back(&param);
                walk.block(*fn->body);
            }

    std::vector<Completion> out;
    std::set<std::string> seen{Marker};
    auto add = [&](const Symbol* symbol) {
        if (symbol && seen.insert(symbol->name).second)
            out.push_back(completionFor(*symbol));
    };
    // Innermost first, so that a shadowed name shows the right declaration.
    for (auto it = walk.patterns.rbegin(); it != walk.patterns.rend(); ++it)
        if (auto found = sema_.patternBinders.find(*it); found != sema_.patternBinders.end())
            for (const Symbol* symbol : found->second)
                add(symbol);
    for (auto it = walk.variables.rbegin(); it != walk.variables.rend(); ++it)
        if (auto found = sema_.declSymbols.find(*it); found != sema_.declSymbols.end())
            add(found->second);
    for (const auto& symbol : sema_.symbols) {
        bool topLevel = symbol->isGlobal || symbol->kind == Symbol::Kind::TypeName ||
                        symbol->kind == Symbol::Kind::Module;
        if (topLevel && (symbol->span.file == root_ || !symbol->span.isValid()))
            add(symbol.get());
    }
    for (const KeywordDoc& entry : keywordDocs())
        out.push_back({std::string(tokenKindName(entry.kind)), Completion::Keyword,
                       isPrimitiveType(entry.kind) ? "type" : "", std::string(entry.doc)});
    return out;
}

namespace {

bool holdsModules(const fs::path& dir) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".anv")
            return true;
    return false;
}

} // namespace

/// The next part of a module path: files and directories under every search directory.
std::vector<Completion> Analysis::modulePaths(const std::string& prefix) const {
    fs::path relative;
    size_t start = 0;
    for (size_t dot; (dot = prefix.find('.', start)) != std::string::npos; start = dot + 1)
        relative /= prefix.substr(start, dot - start);

    std::set<std::string> names;
    for (const fs::path& dir : loader_->searchDirs(dir_)) {
        std::error_code ec;
        for (fs::directory_iterator it(dir / relative, ec), end; !ec && it != end;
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
    std::vector<Completion> out;
    for (const std::string& name : names)
        out.push_back({name, Completion::Module, "module", ""});
    return out;
}

} // namespace anvil::lsp
