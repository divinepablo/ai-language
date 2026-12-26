#include "anvil/ast/print.hpp"

#include <cstdio>

namespace anvil::ast {

namespace {

template <class... Ts> struct Overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts> Overloaded(Ts...) -> Overloaded<Ts...>;

std::string escapeString(const std::string& raw) {
    std::string out;
    out.reserve(raw.size() + 2);
    for (char c : raw) {
        auto u = static_cast<unsigned char>(c);
        switch (c) {
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        case '\r': out += "\\r"; break;
        case '\0': out += "\\0"; break;
        case '\\': out += "\\\\"; break;
        case '"': out += "\\\""; break;
        default:
            if (u < 0x20 || u == 0x7F) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\x%02X", u);
                out += buf;
            } else {
                out += c; // includes UTF-8 bytes >= 0x80, passed through
            }
        }
    }
    return out;
}

std::string formatFloat(double value) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%g", value);
    return buf;
}

class Printer {
public:
    std::string result;

    void file(const SourceFile& f) {
        result += "(file (module ";
        result += f.moduleName.empty() ? "_" : joined(f.moduleName);
        result += ")";
        for (const UseDecl& u : f.uses) {
            result += "\n  (use ";
            result += joined(u.path);
            result += ")";
        }
        for (const Decl& d : f.decls) {
            result += "\n  ";
            decl(d, 2);
        }
        result += ")";
    }

    void decl(const Decl& d, int indent) {
        if (d.isPub)
            result += "(pub ";
        std::visit(
            Overloaded{
                [&](const FnDecl& fn) {
                    result += fn.isExtern ? "(extern-fn " : "(fn ";
                    result += fn.name;
                    result += " (";
                    for (size_t i = 0; i < fn.params.size(); ++i) {
                        if (i > 0)
                            result += " ";
                        result += "(" + fn.params[i].name + " " + typeStr(fn.params[i].type) + ")";
                    }
                    result += ") ";
                    result += fn.returnType ? typeStr(*fn.returnType) : "_";
                    if (fn.body) {
                        newlineIndent(indent + 2);
                        block(*fn.body, indent + 2);
                    }
                    result += ")";
                },
                [&](const StructDecl& s) {
                    result += "(struct " + s.name;
                    for (const FieldDef& field : s.fields) {
                        newlineIndent(indent + 2);
                        result += "(field " + field.name + " " + typeStr(field.type) + ")";
                    }
                    result += ")";
                },
                [&](const ChoiceDecl& c) {
                    result += "(choice " + c.name;
                    for (const ChoiceCase& cc : c.cases) {
                        newlineIndent(indent + 2);
                        result += "(case " + cc.name;
                        for (const FieldDef& field : cc.fields)
                            result += " (" + field.name + " " + typeStr(field.type) + ")";
                        result += ")";
                    }
                    result += ")";
                },
                [&](const ConstDecl& c) { result += "(const " + c.name + " " + exprStr(c.value) + ")"; },
                [&](const GlobalDecl& g) { result += "(global " + varStr(g.decl) + ")"; },
            },
            d.node);
        if (d.isPub)
            result += ")";
    }

    void stmt(const Stmt& s, int indent) {
        std::visit(
            Overloaded{
                [&](const ExprStmt& e) { result += "(expr " + exprStr(e.expr) + ")"; },
                [&](const VarDeclStmt& v) { result += "(var " + varStr(v.decl) + ")"; },
                [&](const AssignStmt& a) {
                    result += "(assign ";
                    result += tokenKindName(a.op);
                    result += " " + exprStr(a.target) + " " + exprStr(a.value) + ")";
                },
                [&](const ReturnStmt& r) {
                    result += r.value ? "(return " + exprStr(*r.value) + ")" : "(return)";
                },
                [&](const IfStmt& i) { ifStmt(i, indent); },
                [&](const WhileStmt& w) {
                    result += "(while " + exprStr(w.cond);
                    newlineIndent(indent + 2);
                    block(w.body, indent + 2);
                    result += ")";
                },
                [&](const ForStmt& f) {
                    result += "(for " + f.var + " " + exprStr(f.rangeBegin) + " " +
                              exprStr(f.rangeEnd);
                    newlineIndent(indent + 2);
                    block(f.body, indent + 2);
                    result += ")";
                },
                [&](const BreakStmt&) { result += "(break)"; },
                [&](const ContinueStmt&) { result += "(continue)"; },
                [&](const MatchStmt& m) {
                    result += "(match " + exprStr(m.scrutinee);
                    for (const MatchArm& arm : m.arms) {
                        newlineIndent(indent + 2);
                        result += "(arm " + patternStr(arm.pattern);
                        newlineIndent(indent + 4);
                        block(arm.body, indent + 4);
                        result += ")";
                    }
                    result += ")";
                },
            },
            s.node);
    }

    void block(const Block& b, int indent) {
        if (b.stmts.empty()) {
            result += "(block)";
            return;
        }
        result += "(block";
        for (const Stmt& s : b.stmts) {
            newlineIndent(indent + 2);
            stmt(s, indent + 2);
        }
        result += ")";
    }

    void newlineIndent(int indent) {
        result += "\n";
        result.append(static_cast<size_t>(indent), ' ');
    }

    void ifStmt(const IfStmt& i, int indent) {
        result += "(if " + exprStr(i.cond);
        newlineIndent(indent + 2);
        block(i.thenBlock, indent + 2);
        if (i.elseBranch) {
            newlineIndent(indent + 2);
            std::visit(Overloaded{
                           [&](const Block& b) { block(b, indent + 2); },
                           [&](const std::unique_ptr<IfStmt>& elif) { ifStmt(*elif, indent + 2); },
                       },
                       *i.elseBranch);
        }
        result += ")";
    }

    static std::string joined(const std::vector<std::string>& parts) {
        std::string out;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i > 0)
                out += ".";
            out += parts[i];
        }
        return out;
    }

    std::string varStr(const VarDecl& v) {
        std::string out = v.name;
        out += " ";
        out += v.type ? typeStr(*v.type) : "_";
        out += " ";
        out += v.init ? exprStr(*v.init) : "_";
        return out;
    }

    std::string patternStr(const Pattern& p) {
        return std::visit(
            Overloaded{
                [&](const WildcardPattern&) -> std::string { return "(pat _)"; },
                [&](const IntPattern& ip) -> std::string {
                    return "(pat int " + std::to_string(ip.value) + ")";
                },
                [&](const CasePattern& cp) -> std::string {
                    std::string out = "(pat case " + cp.caseName;
                    if (!cp.binders.empty()) {
                        out += " (";
                        for (size_t i = 0; i < cp.binders.size(); ++i) {
                            if (i > 0)
                                out += " ";
                            out += cp.binders[i];
                        }
                        out += ")";
                    }
                    return out + ")";
                },
            },
            p.node);
    }

    std::string typeStr(const TypeExpr& t) {
        return std::visit(
            Overloaded{
                [&](const PrimitiveType& p) -> std::string {
                    return "(prim " + std::string(tokenKindName(p.keyword)) + ")";
                },
                [&](const NamedType& n) -> std::string {
                    return "(named " + (n.qualifier.empty() ? "" : n.qualifier + ".") + n.name +
                           ")";
                },
                [&](const PointerType& p) -> std::string {
                    return "(ptr " + typeStr(*p.pointee) + ")";
                },
                [&](const ArrayType& a) -> std::string {
                    return "(array " + exprStr(*a.size) + " " + typeStr(*a.element) + ")";
                },
                [&](const SliceType& s) -> std::string {
                    return "(slice " + typeStr(*s.element) + ")";
                },
                [&](const FnType& f) -> std::string {
                    std::string out = "(fnty (";
                    for (size_t i = 0; i < f.params.size(); ++i) {
                        if (i > 0)
                            out += " ";
                        out += typeStr(f.params[i]);
                    }
                    out += ") ";
                    out += f.returnType ? typeStr(*f.returnType) : "_";
                    return out + ")";
                },
            },
            t.node);
    }

    std::string exprStr(const Expr& e) {
        return std::visit(
            Overloaded{
                [&](const IntLitExpr& i) -> std::string {
                    return "(int " + std::to_string(i.value) + ")";
                },
                [&](const FloatLitExpr& f) -> std::string {
                    return "(float " + formatFloat(f.value) + ")";
                },
                [&](const StringLitExpr& s) -> std::string {
                    return "(str \"" + escapeString(s.value) + "\")";
                },
                [&](const CharLitExpr& c) -> std::string {
                    return "(char " + std::to_string(c.value) + ")";
                },
                [&](const BoolLitExpr& b) -> std::string {
                    return b.value ? "(bool true)" : "(bool false)";
                },
                [&](const IdentExpr& i) -> std::string { return "(ident " + i.name + ")"; },
                [&](const UnaryExpr& u) -> std::string {
                    return "(un " + std::string(unaryOpName(u.op)) + " " + exprStr(*u.operand) +
                           ")";
                },
                [&](const BinaryExpr& b) -> std::string {
                    return "(bin " + std::string(binaryOpName(b.op)) + " " + exprStr(*b.lhs) +
                           " " + exprStr(*b.rhs) + ")";
                },
                [&](const CallExpr& c) -> std::string {
                    std::string out = "(call " + exprStr(*c.callee);
                    for (const Expr& arg : c.args)
                        out += " " + exprStr(arg);
                    return out + ")";
                },
                [&](const IndexExpr& i) -> std::string {
                    return "(index " + exprStr(*i.base) + " " + exprStr(*i.index) + ")";
                },
                [&](const FieldExpr& f) -> std::string {
                    return "(field " + exprStr(*f.base) + " " + f.field + ")";
                },
                [&](const DerefExpr& d) -> std::string {
                    return "(deref " + exprStr(*d.operand) + ")";
                },
                [&](const CastExpr& c) -> std::string {
                    return "(cast " + typeStr(*c.target) + " " + exprStr(*c.value) + ")";
                },
                [&](const SizeOfExpr& s) -> std::string {
                    return "(sizeof " + typeStr(*s.target) + ")";
                },
                [&](const StructLitExpr& s) -> std::string {
                    std::string out = "(structlit " + s.typeName;
                    for (const StructLitField& f : s.fields)
                        out += " (" + f.name + " " + exprStr(*f.value) + ")";
                    return out + ")";
                },
            },
            e.node);
    }
};

} // namespace

std::string_view unaryOpName(UnaryOp op) {
    switch (op) {
    case UnaryOp::Neg:
        return "neg";
    case UnaryOp::Not:
        return "not";
    case UnaryOp::BitNot:
        return "bitnot";
    case UnaryOp::AddrOf:
        return "addrof";
    }
    return "?";
}

std::string_view binaryOpName(BinaryOp op) {
    switch (op) {
    case BinaryOp::Add:
        return "add";
    case BinaryOp::Sub:
        return "sub";
    case BinaryOp::Mul:
        return "mul";
    case BinaryOp::Div:
        return "div";
    case BinaryOp::Rem:
        return "rem";
    case BinaryOp::Eq:
        return "eq";
    case BinaryOp::Ne:
        return "ne";
    case BinaryOp::Lt:
        return "lt";
    case BinaryOp::Le:
        return "le";
    case BinaryOp::Gt:
        return "gt";
    case BinaryOp::Ge:
        return "ge";
    case BinaryOp::LogAnd:
        return "logand";
    case BinaryOp::LogOr:
        return "logor";
    case BinaryOp::BitAnd:
        return "bitand";
    case BinaryOp::BitOr:
        return "bitor";
    case BinaryOp::BitXor:
        return "bitxor";
    case BinaryOp::Shl:
        return "shl";
    case BinaryOp::Shr:
        return "shr";
    }
    return "?";
}

std::string print(const SourceFile& file) {
    Printer p;
    p.file(file);
    return p.result;
}

std::string print(const Decl& decl) {
    Printer p;
    p.decl(decl, 0);
    return p.result;
}

std::string print(const Stmt& stmt) {
    Printer p;
    p.stmt(stmt, 0);
    return p.result;
}

std::string print(const Expr& expr) {
    Printer p;
    return p.exprStr(expr);
}

std::string print(const TypeExpr& type) {
    Printer p;
    return p.typeStr(type);
}

} // namespace anvil::ast
