#pragma once

// The Anvil AST: plain data structs grouped into four variant categories
// (TypeExpr, Expr, Stmt, Decl), visited with std::visit (D-0011). Target- and
// backend-agnostic; every node carries a Span (ARCHITECTURE.md invariant 2).
//
// Definition order matters: types -> expressions -> statements -> declarations,
// so later categories can hold earlier ones by value. Within a category,
// recursion goes through unique_ptr (or vector, which tolerates an incomplete
// element type).

#include "anvil/diagnostics/span.hpp"
#include "anvil/lexer/token.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace anvil::ast {

struct TypeExpr;
struct Expr;
struct Stmt;
using TypeExprPtr = std::unique_ptr<TypeExpr>;
using ExprPtr = std::unique_ptr<Expr>;

// ---------------------------------------------------------------------------
// Types (syntactic; resolved by sema in Phase 3)
// ---------------------------------------------------------------------------

struct PrimitiveType {
    TokenKind keyword; // KwI8..KwIsize
};
struct NamedType {
    std::string qualifier; // module alias for cross-module types ("io.Reader"); empty = local
    std::string name;
};
struct PointerType {
    TypeExprPtr pointee; // ^T
};
struct ArrayType {
    ExprPtr size; // [N]T — size is an expression, const-evaluated in sema
    TypeExprPtr element;
};
struct SliceType {
    TypeExprPtr element; // []T
};
struct FnType {
    std::vector<TypeExpr> params; // fn(T, U) -> R
    TypeExprPtr returnType;       // null when the function returns nothing
};

struct TypeExpr {
    Span span;
    std::variant<PrimitiveType, NamedType, PointerType, ArrayType, SliceType, FnType> node;
};

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------

enum class UnaryOp { Neg, Not, BitNot, AddrOf };
enum class BinaryOp {
    Add, Sub, Mul, Div, Rem,
    Eq, Ne, Lt, Le, Gt, Ge,
    LogAnd, LogOr,
    BitAnd, BitOr, BitXor, Shl, Shr,
};

std::string_view unaryOpName(UnaryOp op);   // "neg", "not", "bitnot", "addrof"
std::string_view binaryOpName(BinaryOp op); // "add", "eq", "logand", ...

struct IntLitExpr {
    uint64_t value;
};
struct FloatLitExpr {
    double value;
};
struct StringLitExpr {
    std::string value; // escapes already resolved by the lexer
};
struct CharLitExpr {
    uint8_t value;
};
struct BoolLitExpr {
    bool value;
};
struct IdentExpr {
    std::string name;
};
struct UnaryExpr {
    UnaryOp op;
    ExprPtr operand;
};
struct BinaryExpr {
    BinaryOp op;
    Span opSpan;
    ExprPtr lhs;
    ExprPtr rhs;
};
struct CallExpr {
    ExprPtr callee;
    std::vector<Expr> args;
};
struct IndexExpr {
    ExprPtr base;
    ExprPtr index;
};
struct FieldExpr {
    ExprPtr base;
    std::string field;
    Span fieldSpan;
};
struct DerefExpr {
    ExprPtr operand; // p^
};
struct CastExpr {
    TypeExprPtr target; // cast(T, expr) — the only conversion form (D-0012)
    ExprPtr value;
};
struct SizeOfExpr {
    TypeExprPtr target; // sizeof(T) — a usize fixed only once a target is known
};
struct StructLitField {
    std::string name;
    Span nameSpan;
    ExprPtr value;
};
struct StructLitExpr {
    std::string typeName; // Point{ x: 1, y: 2 }
    Span typeSpan;
    std::vector<StructLitField> fields;
};

struct Expr {
    Span span;
    std::variant<IntLitExpr, FloatLitExpr, StringLitExpr, CharLitExpr, BoolLitExpr, IdentExpr,
                 UnaryExpr, BinaryExpr, CallExpr, IndexExpr, FieldExpr, DerefExpr, CastExpr,
                 SizeOfExpr, StructLitExpr>
        node;
};

// ---------------------------------------------------------------------------
// Statements
// ---------------------------------------------------------------------------

struct Block {
    Span span;
    std::vector<Stmt> stmts;
};

/// Shared by local statements and module-level globals.
struct VarDecl {
    std::string name;
    Span nameSpan;
    std::optional<TypeExpr> type; // nullopt for `x := e`
    std::optional<Expr> init;     // nullopt means zero-initialized (D-0007)
};

struct ExprStmt {
    Expr expr;
};
struct VarDeclStmt {
    VarDecl decl;
};
struct AssignStmt {
    Expr target;
    TokenKind op; // Assign or a compound-assignment kind (PlusEq, ...)
    Span opSpan;
    Expr value;
};
struct ReturnStmt {
    std::optional<Expr> value;
};

struct IfStmt;
using ElseBranch = std::variant<Block, std::unique_ptr<IfStmt>>; // else { } | else if ...
struct IfStmt {
    Expr cond;
    Block thenBlock;
    std::optional<ElseBranch> elseBranch;
};

struct WhileStmt {
    Expr cond;
    Block body;
};
struct ForStmt {
    std::string var; // for var in begin..end { }
    Span varSpan;
    Expr rangeBegin;
    Expr rangeEnd;
    Block body;
};
struct BreakStmt {};
struct ContinueStmt {};

struct WildcardPattern {};
struct IntPattern {
    uint64_t value; // integer and character literals
};
struct CasePattern {
    std::string caseName;
    Span caseSpan;
    std::vector<std::string> binders; // Circle(r) — empty for bare cases
};
struct Pattern {
    Span span;
    std::variant<WildcardPattern, IntPattern, CasePattern> node;
};
struct MatchArm {
    Pattern pattern;
    Block body;
};
struct MatchStmt {
    Expr scrutinee;
    std::vector<MatchArm> arms;
};

struct Stmt {
    Span span;
    std::variant<ExprStmt, VarDeclStmt, AssignStmt, ReturnStmt, IfStmt, WhileStmt, ForStmt,
                 BreakStmt, ContinueStmt, MatchStmt>
        node;
};

// ---------------------------------------------------------------------------
// Declarations
// ---------------------------------------------------------------------------

struct Param {
    std::string name;
    Span nameSpan;
    TypeExpr type;
};
struct FnDecl {
    std::string name;
    Span nameSpan;
    std::vector<Param> params;
    std::optional<TypeExpr> returnType; // nullopt: returns nothing
    std::optional<Block> body;          // nullopt for extern functions
    bool isExtern = false;
};
struct FieldDef {
    std::string name;
    Span nameSpan;
    TypeExpr type;
};
struct StructDecl {
    std::string name;
    Span nameSpan;
    std::vector<FieldDef> fields;
};
struct ChoiceCase {
    std::string name;
    Span nameSpan;
    std::vector<FieldDef> fields; // payload; empty for bare cases
};
struct ChoiceDecl {
    std::string name;
    Span nameSpan;
    std::vector<ChoiceCase> cases;
};
struct ConstDecl {
    std::string name;
    Span nameSpan;
    Expr value;
};
struct GlobalDecl {
    VarDecl decl;
};

struct Decl {
    Span span;
    bool isPub = false; // `pub`: other modules may use the name
    std::variant<FnDecl, StructDecl, ChoiceDecl, ConstDecl, GlobalDecl> node;
};

struct UseDecl {
    std::vector<std::string> path; // use std.io
    Span span;
};

struct SourceFile {
    std::vector<std::string> moduleName; // empty when the header was missing
    Span moduleSpan;
    std::vector<UseDecl> uses;
    std::vector<Decl> decls;
};

} // namespace anvil::ast
