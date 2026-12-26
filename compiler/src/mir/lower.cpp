#include "anvil/mir/lower.hpp"

#include <cassert>
#include <unordered_map>
#include <utility>
#include <variant>

namespace anvil::mir {

namespace {

template <class... Ts> struct Overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts> Overloaded(Ts...) -> Overloaded<Ts...>;

bool isTerminator(Op op) {
    switch (op) {
    case Op::Br:
    case Op::CondBr:
    case Op::Ret:
    case Op::RetVoid:
    case Op::Unreachable:
        return true;
    default:
        return false;
    }
}

/// Aggregates live in memory; registers of these types hold pointers (D-0017).
bool isAggregate(TypeRef type) {
    switch (type->kind) {
    case sema::Type::Kind::Struct:
    case sema::Type::Kind::Choice:
    case sema::Type::Kind::Array:
    case sema::Type::Kind::Slice:
        return true;
    default:
        return false;
    }
}

class Lowerer {
public:
    Lowerer(Module& module, const sema::SemaResult& sema, DiagnosticEngine& diags,
            const LowerOptions& options)
        : m_(module), sema_(sema), diags_(diags), checks_(options.checks) {}

    void run(const std::vector<const ast::SourceFile*>& files) {
        m_.name = files[0]->moduleName.empty() ? "main" : joined(files[0]->moduleName);
        for (const ast::SourceFile* file : files)
            m_.files.push_back(file->moduleSpan.file);

        for (const ast::SourceFile* file : files) {
            for (const ast::Decl& decl : file->decls) {
                if (const auto* g = std::get_if<ast::GlobalDecl>(&decl.node))
                    lowerGlobal(*g);
            }
        }
        if (checks_)
            findRuntime(files);
        for (const ast::SourceFile* file : files) {
            // The runtime reports failures; it cannot depend on itself.
            instrument_ = checks_ && file != runtime_.file;
            for (const ast::Decl& decl : file->decls) {
                if (const auto* fn = std::get_if<ast::FnDecl>(&decl.node))
                    lowerFunction(*fn);
            }
        }
    }

private:
    Module& m_;
    const sema::SemaResult& sema_;
    DiagnosticEngine& diags_;

    // The parts of RuntimeModule that checks use; see stdlib/std/panic.anv.
    struct Runtime {
        const ast::SourceFile* file = nullptr;
        std::unordered_map<std::string, const sema::Symbol*> functions;
        const sema::Symbol* top = nullptr; // ^Frame
        TypeRef frameType = nullptr;
    };
    const SourceManager* checks_;
    Runtime runtime_;
    bool instrument_ = false;  // the current file gets checks
    ValueId frame_ = 0;        // the current function's Frame, when instrumented
    LineCol marked_;           // the position the frame holds, as far as this block knows
    BlockId markedBlock_ = 0;
    Span scope_; // the innermost block around the statement being lowered

    Function* fn_ = nullptr;
    BlockId cur_ = 0;
    std::unordered_map<const sema::Symbol*, SlotId> slotOf_;
    struct LoopTargets {
        BlockId continueTo;
        BlockId breakTo;
    };
    std::vector<LoopTargets> loops_;

    static std::string joined(const std::vector<std::string>& parts) {
        std::string out;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i > 0)
                out += ".";
            out += parts[i];
        }
        return out;
    }

    // -----------------------------------------------------------------------
    // Emission helpers
    // -----------------------------------------------------------------------

    Block& block(BlockId id) { return fn_->blocks[id]; }

    BlockId newBlock() {
        BlockId id = static_cast<BlockId>(fn_->blocks.size());
        fn_->blocks.push_back(Block{id, {}});
        return id;
    }

    bool terminated() const {
        const auto& insts = fn_->blocks[cur_].insts;
        return !insts.empty() && isTerminator(insts.back().op);
    }

    ValueId newValue() { return fn_->numValues++; }

    Inst& emit(Inst inst) {
        block(cur_).insts.push_back(std::move(inst));
        return block(cur_).insts.back();
    }

    /// Emits a terminator, then continues in a fresh block so later statements
    /// always have somewhere to go (unreachable blocks are pruned afterwards).
    void emitTerminator(Inst inst) {
        if (!terminated())
            emit(std::move(inst));
        cur_ = newBlock();
    }

    void emitBr(BlockId target, Span span) {
        Inst inst;
        inst.op = Op::Br;
        inst.target0 = target;
        inst.span = span;
        emitTerminator(std::move(inst));
    }

    ValueId emitValue(Op op, TypeRef type, std::vector<ValueId> args, Span span) {
        Inst inst;
        inst.op = op;
        inst.type = type;
        inst.result = newValue();
        inst.args = std::move(args);
        inst.span = span;
        return emit(std::move(inst)).result;
    }

    ValueId constInt(TypeRef type, uint64_t value, Span span) {
        Inst inst;
        inst.op = Op::ConstInt;
        inst.type = type;
        inst.result = newValue();
        inst.imm = value;
        inst.span = span;
        return emit(std::move(inst)).result;
    }

    ValueId constFloat(TypeRef type, double value, Span span) {
        Inst inst;
        inst.op = Op::ConstFloat;
        inst.type = type;
        inst.result = newValue();
        inst.fimm = value;
        inst.span = span;
        return emit(std::move(inst)).result;
    }

    ValueId slotAddr(SlotId slot, Span span) {
        Inst inst;
        inst.op = Op::SlotAddr;
        inst.type = types().pointerTo(fn_->slots[slot].type);
        inst.result = newValue();
        inst.imm = slot;
        inst.span = span;
        return emit(std::move(inst)).result;
    }

    void store(ValueId addr, ValueId value, TypeRef valueType, Span span) {
        Inst inst;
        inst.op = Op::Store;
        inst.type = valueType;
        inst.args = {addr, value};
        inst.span = span;
        emit(std::move(inst));
    }

    ValueId load(ValueId addr, TypeRef type, Span span) {
        return emitValue(Op::Load, type, {addr}, span);
    }

    void memCopy(ValueId dst, ValueId src, TypeRef type, Span span) {
        Inst inst;
        inst.op = Op::MemCopy;
        inst.type = type;
        inst.args = {dst, src};
        inst.span = span;
        emit(std::move(inst));
    }

    void memZero(ValueId ptr, TypeRef type, Span span) {
        Inst inst;
        inst.op = Op::MemZero;
        inst.type = type;
        inst.args = {ptr};
        inst.span = span;
        emit(std::move(inst));
    }

    /// &aggregate.member — auxType names the aggregate, imm the member index.
    ValueId fieldAddr(ValueId base, TypeRef aggregate, uint32_t index, TypeRef fieldType,
                      Span span) {
        Inst inst;
        inst.op = Op::FieldAddr;
        inst.type = types().pointerTo(fieldType);
        inst.auxType = aggregate;
        inst.result = newValue();
        inst.args = {base};
        inst.imm = index;
        inst.span = span;
        return emit(std::move(inst)).result;
    }

    /// A fresh anonymous stack slot (aggregate temporaries).
    SlotId tempSlot(const char* name, TypeRef type) { return addSlot(name, type); }

    /// TypeContext is logically const here, but interning creates types on demand.
    sema::TypeContext& types() const {
        return const_cast<sema::TypeContext&>(sema_.types);
    }

    SlotId addSlot(std::string name, TypeRef type, Span span = {}) {
        SlotId id = static_cast<SlotId>(fn_->slots.size());
        fn_->slots.push_back(Slot{std::move(name), type, span, scope_});
        return id;
    }

    TypeRef typeOf(const ast::Expr& expr) const {
        auto it = sema_.exprTypes.find(&expr);
        assert(it != sema_.exprTypes.end() && "expression was not type-checked");
        return it->second;
    }

    const sema::Symbol* symbolOf(const ast::Expr& expr) const {
        auto it = sema_.identRefs.find(&expr);
        return it == sema_.identRefs.end() ? nullptr : it->second;
    }

    const sema::Symbol* declSymbol(const void* node) const {
        auto it = sema_.declSymbols.find(node);
        return it == sema_.declSymbols.end() ? nullptr : it->second;
    }

    // -----------------------------------------------------------------------
    // Declarations
    // -----------------------------------------------------------------------

    void lowerGlobal(const ast::GlobalDecl& decl) {
        const sema::Symbol* sym = declSymbol(&decl.decl);
        if (!sym || !sym->type)
            return;
        GlobalVar g;
        g.name = sym->linkName.empty() ? sym->name : sym->linkName;
        g.symbol = sym;
        g.type = sym->type;
        g.initIsFloat = sym->constIsFloat;
        g.initInt = sym->constInt;
        g.initFloat = sym->constFloat;
        m_.globals.push_back(std::move(g));
    }

    void lowerFunction(const ast::FnDecl& decl) {
        const sema::Symbol* sym = declSymbol(&decl);
        if (!sym || !sym->type)
            return;

        Function fn;
        fn.name = sym->linkName.empty() ? decl.name : sym->linkName;
        fn.symbol = sym;
        fn.type = sym->type;
        fn.isExtern = decl.isExtern;
        fn.numParams = static_cast<uint32_t>(decl.params.size());

        if (decl.isExtern) {
            m_.functions.push_back(std::move(fn));
            return;
        }

        m_.functions.push_back(std::move(fn));
        fn_ = &m_.functions.back();
        slotOf_.clear();
        loops_.clear();
        cur_ = newBlock();
        scope_ = decl.body->span;

        for (size_t i = 0; i < decl.params.size(); ++i) {
            const ast::Param& param = decl.params[i];
            const sema::Symbol* psym = declSymbol(&param);
            SlotId slot = addSlot(param.name, fn_->type->fnParams[i], param.nameSpan);
            if (psym)
                slotOf_[psym] = slot;
        }
        if (instrument_)
            pushFrame(decl);

        for (const ast::Stmt& stmt : decl.body->stmts)
            lowerStmt(stmt);

        // Close every block: sema guarantees value-returning paths, so a
        // fallthrough in such a function is genuinely unreachable.
        for (Block& b : fn_->blocks) {
            if (!b.insts.empty() && isTerminator(b.insts.back().op))
                continue;
            cur_ = b.id;
            popFrame(decl.nameSpan);
            Inst inst;
            inst.op = fn_->type->fnReturn->isVoid() ? Op::RetVoid : Op::Unreachable;
            inst.span = decl.nameSpan;
            b.insts.push_back(std::move(inst));
        }
        pruneUnreachableBlocks();
        fn_ = nullptr;
    }

    /// Statement lowering opens a fresh block after every terminator, which
    /// leaves empty orphans wherever nothing branched back. Drop everything
    /// unreachable from entry and renumber, preserving relative order so MIR
    /// dumps stay readable and stable.
    void pruneUnreachableBlocks() {
        std::vector<bool> reachable(fn_->blocks.size(), false);
        std::vector<BlockId> worklist{0};
        reachable[0] = true;
        while (!worklist.empty()) {
            BlockId id = worklist.back();
            worklist.pop_back();
            const Inst& terminator = fn_->blocks[id].insts.back();
            auto visit = [&](BlockId target) {
                if (target < reachable.size() && !reachable[target]) {
                    reachable[target] = true;
                    worklist.push_back(target);
                }
            };
            if (terminator.op == Op::Br) {
                visit(terminator.target0);
            } else if (terminator.op == Op::CondBr) {
                visit(terminator.target0);
                visit(terminator.target1);
            }
        }

        std::vector<BlockId> remap(fn_->blocks.size(), 0);
        std::vector<Block> kept;
        kept.reserve(fn_->blocks.size());
        for (size_t i = 0; i < fn_->blocks.size(); ++i) {
            if (!reachable[i])
                continue;
            remap[i] = static_cast<BlockId>(kept.size());
            kept.push_back(std::move(fn_->blocks[i]));
            kept.back().id = remap[i];
        }
        for (Block& b : kept) {
            Inst& terminator = b.insts.back();
            if (terminator.op == Op::Br) {
                terminator.target0 = remap[terminator.target0];
            } else if (terminator.op == Op::CondBr) {
                terminator.target0 = remap[terminator.target0];
                terminator.target1 = remap[terminator.target1];
            }
        }
        fn_->blocks = std::move(kept);
    }

    // -----------------------------------------------------------------------
    // Statements
    // -----------------------------------------------------------------------

    void lowerStmt(const ast::Stmt& stmt) {
        mark(stmt.span);
        std::visit(
            Overloaded{
                [&](const ast::ExprStmt& s) { (void)lowerExpr(s.expr); },
                [&](const ast::VarDeclStmt& s) { lowerVarDecl(s.decl); },
                [&](const ast::AssignStmt& s) { lowerAssign(s); },
                [&](const ast::ReturnStmt& s) { lowerReturn(s, stmt.span); },
                [&](const ast::IfStmt& s) { lowerIf(s, stmt.span); },
                [&](const ast::WhileStmt& s) { lowerWhile(s, stmt.span); },
                [&](const ast::ForStmt& s) { lowerFor(s, stmt.span); },
                [&](const ast::BreakStmt&) {
                    if (!loops_.empty())
                        emitBr(loops_.back().breakTo, stmt.span);
                },
                [&](const ast::ContinueStmt&) {
                    if (!loops_.empty())
                        emitBr(loops_.back().continueTo, stmt.span);
                },
                [&](const ast::MatchStmt& s) { lowerMatch(s, stmt.span); },
            },
            stmt.node);
    }

    void lowerBlockStmts(const ast::Block& b) {
        Span outer = std::exchange(scope_, b.span);
        for (const ast::Stmt& stmt : b.stmts)
            lowerStmt(stmt);
        scope_ = outer;
    }

    void lowerVarDecl(const ast::VarDecl& decl) {
        const sema::Symbol* sym = declSymbol(&decl);
        if (!sym || !sym->type)
            return;
        SlotId slot = addSlot(decl.name, sym->type, decl.nameSpan);
        slotOf_[sym] = slot;
        if (!decl.init)
            return; // slots are zero-initialized at entry (D-0007)
        ValueId value = lowerExpr(*decl.init);
        ValueId addr = slotAddr(slot, decl.nameSpan);
        if (isAggregate(sym->type))
            memCopy(addr, value, sym->type, decl.nameSpan);
        else
            store(addr, value, sym->type, decl.nameSpan);
    }

    void lowerAssign(const ast::AssignStmt& s) {
        TypeRef targetType = typeOf(s.target);
        ValueId addr = lowerAddress(s.target);
        if (s.op == TokenKind::Assign) {
            ValueId value = lowerExpr(s.value);
            if (isAggregate(targetType))
                memCopy(addr, value, targetType, s.opSpan);
            else
                store(addr, value, targetType, s.opSpan);
            return;
        }
        ValueId oldValue = load(addr, targetType, s.opSpan);
        ValueId rhs = lowerExpr(s.value);
        ValueId newValue =
            applyBinary(compoundOp(s.op), targetType, typeOf(s.value), oldValue, rhs, s.opSpan);
        store(addr, newValue, targetType, s.opSpan);
    }

    static ast::BinaryOp compoundOp(TokenKind op) {
        switch (op) {
        case TokenKind::PlusEq: return ast::BinaryOp::Add;
        case TokenKind::MinusEq: return ast::BinaryOp::Sub;
        case TokenKind::StarEq: return ast::BinaryOp::Mul;
        case TokenKind::SlashEq: return ast::BinaryOp::Div;
        case TokenKind::PercentEq: return ast::BinaryOp::Rem;
        case TokenKind::AmpEq: return ast::BinaryOp::BitAnd;
        case TokenKind::PipeEq: return ast::BinaryOp::BitOr;
        case TokenKind::TildeEq: return ast::BinaryOp::BitXor;
        case TokenKind::ShlEq: return ast::BinaryOp::Shl;
        case TokenKind::ShrEq: return ast::BinaryOp::Shr;
        default: assert(false && "not a compound assignment"); return ast::BinaryOp::Add;
        }
    }

    void lowerReturn(const ast::ReturnStmt& s, Span span) {
        if (!s.value) {
            popFrame(span);
            Inst inst;
            inst.op = Op::RetVoid;
            inst.span = span;
            emitTerminator(std::move(inst));
            return;
        }
        ValueId value = lowerExpr(*s.value); // aggregates: a pointer (sret in backend)
        popFrame(span);
        Inst inst;
        inst.op = Op::Ret;
        inst.type = typeOf(*s.value);
        inst.args = {value};
        inst.span = span;
        emitTerminator(std::move(inst));
    }

    void lowerIf(const ast::IfStmt& s, Span span) {
        ValueId cond = lowerExpr(s.cond);
        BlockId thenBlock = newBlock();
        BlockId elseBlock = newBlock();
        BlockId mergeBlock = newBlock();

        Inst branch;
        branch.op = Op::CondBr;
        branch.args = {cond};
        branch.target0 = thenBlock;
        branch.target1 = s.elseBranch ? elseBlock : mergeBlock;
        branch.span = span;
        emitTerminator(std::move(branch));

        cur_ = thenBlock;
        lowerBlockStmts(s.thenBlock);
        emitBr(mergeBlock, span);

        if (s.elseBranch) {
            cur_ = elseBlock;
            std::visit(Overloaded{
                           [&](const ast::Block& b) { lowerBlockStmts(b); },
                           [&](const std::unique_ptr<ast::IfStmt>& elif) {
                               lowerIf(*elif, span);
                           },
                       },
                       *s.elseBranch);
            emitBr(mergeBlock, span);
        }

        cur_ = mergeBlock;
    }

    void lowerWhile(const ast::WhileStmt& s, Span span) {
        BlockId condBlock = newBlock();
        BlockId bodyBlock = newBlock();
        BlockId exitBlock = newBlock();

        emitBr(condBlock, span);

        cur_ = condBlock;
        mark(s.cond.span);
        ValueId cond = lowerExpr(s.cond);
        Inst branch;
        branch.op = Op::CondBr;
        branch.args = {cond};
        branch.target0 = bodyBlock;
        branch.target1 = exitBlock;
        branch.span = span;
        emitTerminator(std::move(branch));

        cur_ = bodyBlock;
        loops_.push_back({condBlock, exitBlock});
        lowerBlockStmts(s.body);
        loops_.pop_back();
        emitBr(condBlock, span);

        cur_ = exitBlock;
    }

    void lowerFor(const ast::ForStmt& s, Span span) {
        const sema::Symbol* sym = declSymbol(&s);
        if (!sym || !sym->type || sym->type->isError())
            return;
        TypeRef indexType = sym->type;

        Span outer = std::exchange(scope_, span);
        SlotId slot = addSlot(s.var, indexType, s.varSpan);
        slotOf_[sym] = slot;

        ValueId begin = lowerExpr(s.rangeBegin);
        ValueId varAddr = slotAddr(slot, s.varSpan);
        store(varAddr, begin, indexType, s.varSpan);
        // The bound is evaluated once, in a block that dominates the loop.
        ValueId end = lowerExpr(s.rangeEnd);

        BlockId condBlock = newBlock();
        BlockId bodyBlock = newBlock();
        BlockId stepBlock = newBlock();
        BlockId exitBlock = newBlock();

        emitBr(condBlock, span);

        cur_ = condBlock;
        ValueId curAddr = slotAddr(slot, s.varSpan);
        ValueId curValue = load(curAddr, indexType, s.varSpan);
        Inst cmp;
        cmp.op = Op::ICmp;
        cmp.type = types().boolType();
        cmp.result = newValue();
        cmp.args = {curValue, end};
        cmp.pred = sema::isSignedInteger(indexType) ? CmpPred::Slt : CmpPred::Ult;
        cmp.span = span;
        ValueId cond = emit(std::move(cmp)).result;

        Inst branch;
        branch.op = Op::CondBr;
        branch.args = {cond};
        branch.target0 = bodyBlock;
        branch.target1 = exitBlock;
        branch.span = span;
        emitTerminator(std::move(branch));

        cur_ = bodyBlock;
        loops_.push_back({stepBlock, exitBlock});
        lowerBlockStmts(s.body);
        loops_.pop_back();
        emitBr(stepBlock, span);

        cur_ = stepBlock;
        ValueId stepAddr = slotAddr(slot, s.varSpan);
        ValueId stepValue = load(stepAddr, indexType, s.varSpan);
        ValueId one = constInt(indexType, 1, s.varSpan);
        ValueId next = emitValue(Op::IAdd, indexType, {stepValue, one}, s.varSpan);
        store(stepAddr, next, indexType, s.varSpan);
        emitBr(condBlock, span);

        cur_ = exitBlock;
        scope_ = outer;
    }

    // -----------------------------------------------------------------------
    // Expressions — rvalues (aggregate-typed results are storage pointers)
    // -----------------------------------------------------------------------

    ValueId lowerExpr(const ast::Expr& expr) {
        TypeRef type = typeOf(expr);
        if (type->isError())
            return constInt(types().prim(sema::PrimKind::I32), 0, expr.span);

        // Choice case construction reuses field/call syntax; intercept before
        // the generic paths (the "callee"/"base" is a type, not a value).
        if (const auto* call = std::get_if<ast::CallExpr>(&expr.node)) {
            if (auto ref = caseConstruction(*call->callee))
                return lowerChoiceConstruct(*ref, call->args, expr.span);
        }
        if (std::holds_alternative<ast::FieldExpr>(expr.node)) {
            if (auto ref = caseConstruction(expr))
                return lowerChoiceConstruct(*ref, {}, expr.span);
            // Module-qualified name (io.print_i32, io.MAX): sema resolved it
            // to a symbol; treat exactly like an identifier use.
            if (const sema::Symbol* sym = symbolOf(expr)) {
                if (sym->kind == sema::Symbol::Kind::Const ||
                    sym->kind == sema::Symbol::Kind::Fn ||
                    (sym->kind == sema::Symbol::Kind::Var && sym->isGlobal))
                    return lowerSymbolValue(sym, expr, type);
            }
        }

        return std::visit(
            Overloaded{
                [&](const ast::IntLitExpr& e) { return constInt(type, e.value, expr.span); },
                [&](const ast::FloatLitExpr& e) {
                    return constFloat(type, e.value, expr.span);
                },
                [&](const ast::CharLitExpr& e) {
                    return constInt(type, e.value, expr.span);
                },
                [&](const ast::BoolLitExpr& e) {
                    return constInt(type, e.value ? 1 : 0, expr.span);
                },
                [&](const ast::StringLitExpr& e) {
                    return lowerStringLit(e, expr, type);
                },
                [&](const ast::IdentExpr&) { return lowerIdentValue(expr, type); },
                [&](const ast::UnaryExpr& e) { return lowerUnary(e, expr, type); },
                [&](const ast::BinaryExpr& e) { return lowerBinary(e, expr, type); },
                [&](const ast::CallExpr& e) { return lowerCall(e, expr, type); },
                [&](const ast::IndexExpr&) { return loadOrAddr(expr, type); },
                [&](const ast::FieldExpr&) { return loadOrAddr(expr, type); },
                [&](const ast::DerefExpr&) { return loadOrAddr(expr, type); },
                [&](const ast::CastExpr& e) { return lowerCast(e, expr, type); },
                [&](const ast::SizeOfExpr& e) {
                    Inst inst;
                    inst.op = Op::SizeOf;
                    inst.type = type; // usize
                    inst.auxType = sema_.typeRefs.at(e.target.get());
                    inst.result = newValue();
                    inst.span = expr.span;
                    return emit(std::move(inst)).result;
                },
                [&](const ast::StructLitExpr& e) { return lowerStructLit(e, expr, type); },
            },
            expr.node);
    }

    /// Shared rvalue path for place expressions: compute the address, then
    /// load scalars; for aggregates the address *is* the value.
    ValueId loadOrAddr(const ast::Expr& expr, TypeRef type) {
        ValueId addr = lowerAddress(expr);
        return isAggregate(type) ? addr : load(addr, type, expr.span);
    }

    /// String literals: a raw NUL-terminated ^u8 where FFI expects one, or a
    /// full str header {ptr, len} otherwise (D-0017). Both share one global.
    ValueId lowerStringLit(const ast::StringLitExpr& e, const ast::Expr& expr, TypeRef type) {
        TypeRef bytePtr = types().pointerTo(types().prim(sema::PrimKind::U8));
        Inst inst;
        inst.op = Op::ConstString;
        inst.type = bytePtr;
        inst.result = newValue();
        inst.imm = internString(e.value);
        inst.span = expr.span;
        ValueId dataPtr = emit(std::move(inst)).result;
        if (type->kind == sema::Type::Kind::Pointer)
            return dataPtr;

        TypeRef usize = types().prim(sema::PrimKind::Usize);
        SlotId slot = tempSlot("str.tmp", type);
        ValueId base = slotAddr(slot, expr.span);
        ValueId ptrField = fieldAddr(base, type, 0, bytePtr, expr.span);
        store(ptrField, dataPtr, bytePtr, expr.span);
        ValueId lenField = fieldAddr(base, type, 1, usize, expr.span);
        store(lenField, constInt(usize, e.value.size(), expr.span), usize, expr.span);
        return base;
    }

    uint64_t internString(const std::string& value) {
        for (size_t i = 0; i < m_.strings.size(); ++i)
            if (m_.strings[i] == value)
                return i;
        m_.strings.push_back(value);
        return m_.strings.size() - 1;
    }

    ValueId lowerIdentValue(const ast::Expr& expr, TypeRef type) {
        const sema::Symbol* sym = symbolOf(expr);
        if (!sym)
            return constInt(type, 0, expr.span);
        return lowerSymbolValue(sym, expr, type);
    }

    /// Value of a resolved symbol — shared by plain identifiers and
    /// module-qualified names.
    ValueId lowerSymbolValue(const sema::Symbol* sym, const ast::Expr& expr, TypeRef type) {
        switch (sym->kind) {
        case sema::Symbol::Kind::Const:
            // Constants are compile-time values; materialize at each use.
            if (sym->constIsFloat)
                return constFloat(type, sym->constFloat, expr.span);
            return constInt(type, sym->constInt, expr.span);
        case sema::Symbol::Kind::Fn: {
            Inst inst;
            inst.op = Op::FnAddr;
            inst.type = type;
            inst.result = newValue();
            inst.symbol = sym;
            inst.span = expr.span;
            return emit(std::move(inst)).result;
        }
        default:
            return loadOrAddr(expr, type);
        }
    }

    // -----------------------------------------------------------------------
    // Choice construction and match
    // -----------------------------------------------------------------------

    struct CaseRef {
        TypeRef choice;
        const sema::Type::Case* c;
        uint32_t index;
    };

    /// Recognizes `Choice.Case` — a FieldExpr whose base identifier resolved to
    /// a choice type name (sema recorded the resolution).
    std::optional<CaseRef> caseConstruction(const ast::Expr& expr) {
        const auto* field = std::get_if<ast::FieldExpr>(&expr.node);
        if (!field)
            return std::nullopt;
        const sema::Symbol* sym = symbolOf(*field->base);
        if (!sym || sym->kind != sema::Symbol::Kind::TypeName || !sym->type ||
            sym->type->kind != sema::Type::Kind::Choice)
            return std::nullopt;
        const sema::Type::Case* c = sym->type->findCase(field->field);
        if (!c)
            return std::nullopt;
        auto index = static_cast<uint32_t>(c - sym->type->cases.data());
        return CaseRef{sym->type, c, index};
    }

    /// Builds a choice value in a fresh temp: zero, tag, then payload fields.
    ValueId lowerChoiceConstruct(const CaseRef& ref,
                                 const std::vector<ast::Expr>& args, Span span) {
        SlotId slot = tempSlot("choice.tmp", ref.choice);
        ValueId base = slotAddr(slot, span);
        memZero(base, ref.choice, span);

        TypeRef tagType = types().prim(sema::PrimKind::U32);
        ValueId tagPtr = fieldAddr(base, ref.choice, 0, tagType, span);
        store(tagPtr, constInt(tagType, ref.index, span), tagType, span);

        if (!ref.c->fields.empty() && !args.empty()) {
            TypeRef payload = ref.c->payloadStruct;
            ValueId payloadPtr = fieldAddr(base, ref.choice, 1, payload, span);
            for (size_t i = 0; i < args.size() && i < ref.c->fields.size(); ++i) {
                TypeRef fieldType = ref.c->fields[i].type;
                ValueId fieldPtr = fieldAddr(payloadPtr, payload, static_cast<uint32_t>(i),
                                             fieldType, args[i].span);
                ValueId value = lowerExpr(args[i]);
                if (isAggregate(fieldType))
                    memCopy(fieldPtr, value, fieldType, args[i].span);
                else
                    store(fieldPtr, value, fieldType, args[i].span);
            }
        }
        return base;
    }

    void lowerMatch(const ast::MatchStmt& s, Span span) {
        TypeRef st = typeOf(s.scrutinee);
        if (st->isError())
            return;
        bool onChoice = st->kind == sema::Type::Kind::Choice;
        TypeRef tagType = types().prim(sema::PrimKind::U32);

        ValueId scrutineePtr = 0;
        ValueId discriminant;
        if (onChoice) {
            scrutineePtr = lowerExpr(s.scrutinee); // aggregate rvalue == address
            ValueId tagPtr = fieldAddr(scrutineePtr, st, 0, tagType, span);
            discriminant = load(tagPtr, tagType, span);
        } else {
            discriminant = lowerExpr(s.scrutinee);
        }

        BlockId endBlock = newBlock();

        for (const ast::MatchArm& arm : s.arms) {
            BlockId armBlock = newBlock();
            BlockId nextBlock = newBlock();
            const sema::Type::Case* armCase = nullptr;
            const ast::CasePattern* casePattern = nullptr;

            std::visit(
                Overloaded{
                    [&](const ast::WildcardPattern&) { emitBr(armBlock, arm.pattern.span); },
                    [&](const ast::IntPattern& p) {
                        ValueId expected = constInt(st, p.value, arm.pattern.span);
                        Inst cmp;
                        cmp.op = Op::ICmp;
                        cmp.type = types().boolType();
                        cmp.result = newValue();
                        cmp.args = {discriminant, expected};
                        cmp.pred = CmpPred::Eq;
                        cmp.span = arm.pattern.span;
                        ValueId cond = emit(std::move(cmp)).result;
                        Inst branch;
                        branch.op = Op::CondBr;
                        branch.args = {cond};
                        branch.target0 = armBlock;
                        branch.target1 = nextBlock;
                        branch.span = arm.pattern.span;
                        emitTerminator(std::move(branch));
                    },
                    [&](const ast::CasePattern& p) {
                        armCase = st->findCase(p.caseName);
                        casePattern = &p;
                        uint32_t index =
                            armCase ? static_cast<uint32_t>(armCase - st->cases.data()) : 0;
                        ValueId expected = constInt(tagType, index, arm.pattern.span);
                        Inst cmp;
                        cmp.op = Op::ICmp;
                        cmp.type = types().boolType();
                        cmp.result = newValue();
                        cmp.args = {discriminant, expected};
                        cmp.pred = CmpPred::Eq;
                        cmp.span = arm.pattern.span;
                        ValueId cond = emit(std::move(cmp)).result;
                        Inst branch;
                        branch.op = Op::CondBr;
                        branch.args = {cond};
                        branch.target0 = armBlock;
                        branch.target1 = nextBlock;
                        branch.span = arm.pattern.span;
                        emitTerminator(std::move(branch));
                    },
                },
                arm.pattern.node);

            cur_ = armBlock;
            Span outer = std::exchange(scope_, arm.body.span);
            if (armCase && casePattern && !casePattern->binders.empty()) {
                auto bindersIt = sema_.patternBinders.find(casePattern);
                TypeRef payload = armCase->payloadStruct;
                ValueId payloadPtr =
                    fieldAddr(scrutineePtr, st, 1, payload, arm.pattern.span);
                size_t count = bindersIt == sema_.patternBinders.end()
                                   ? 0
                                   : bindersIt->second.size();
                for (size_t i = 0; i < count && i < armCase->fields.size(); ++i) {
                    const sema::Symbol* bsym = bindersIt->second[i];
                    TypeRef fieldType = armCase->fields[i].type;
                    SlotId binderSlot = addSlot(bsym->name, fieldType, arm.pattern.span);
                    slotOf_[bsym] = binderSlot;
                    ValueId fieldPtr =
                        fieldAddr(payloadPtr, payload, static_cast<uint32_t>(i), fieldType,
                                  arm.pattern.span);
                    ValueId binderAddr = slotAddr(binderSlot, arm.pattern.span);
                    if (isAggregate(fieldType)) {
                        memCopy(binderAddr, fieldPtr, fieldType, arm.pattern.span);
                    } else {
                        ValueId value = load(fieldPtr, fieldType, arm.pattern.span);
                        store(binderAddr, value, fieldType, arm.pattern.span);
                    }
                }
            }
            lowerBlockStmts(arm.body);
            scope_ = outer;
            emitBr(endBlock, span);

            cur_ = nextBlock;
        }

        // No arm matched: sema's exhaustiveness rules make this unreachable,
        // but the block still needs a terminator.
        emitBr(endBlock, span);
        cur_ = endBlock;
    }

    ValueId lowerStructLit(const ast::StructLitExpr& e, const ast::Expr& expr, TypeRef type) {
        SlotId slot = tempSlot("lit.tmp", type);
        ValueId base = slotAddr(slot, expr.span);
        // Unmentioned fields are zero (D-0007); temps are reused across loop
        // iterations, so zero explicitly at every evaluation.
        memZero(base, type, expr.span);
        for (const ast::StructLitField& field : e.fields) {
            const sema::Type::Field* info = type->findField(field.name);
            if (!info)
                continue; // sema already diagnosed
            auto index = static_cast<uint32_t>(info - type->fields.data());
            ValueId fieldPtr = fieldAddr(base, type, index, info->type, field.nameSpan);
            ValueId value = lowerExpr(*field.value);
            if (isAggregate(info->type))
                memCopy(fieldPtr, value, info->type, field.nameSpan);
            else
                store(fieldPtr, value, info->type, field.nameSpan);
        }
        return base;
    }

    ValueId lowerUnary(const ast::UnaryExpr& e, const ast::Expr& expr, TypeRef type) {
        switch (e.op) {
        case ast::UnaryOp::AddrOf:
            // '&a[a.len]' is a valid end pointer, although 'a[a.len]' is no element.
            if (const auto* index = std::get_if<ast::IndexExpr>(&e.operand->node))
                return lowerIndexAddress(*index, e.operand->span, /*allowEnd=*/true);
            return lowerAddress(*e.operand);
        case ast::UnaryOp::Neg: {
            ValueId operand = lowerExpr(*e.operand);
            if (sema::isFloat(type))
                return emitValue(Op::FNeg, type, {operand}, expr.span);
            ValueId zero = constInt(type, 0, expr.span);
            return emitValue(Op::ISub, type, {zero, operand}, expr.span);
        }
        case ast::UnaryOp::Not: {
            ValueId operand = lowerExpr(*e.operand);
            ValueId one = constInt(type, 1, expr.span);
            return emitValue(Op::Xor, type, {operand, one}, expr.span);
        }
        case ast::UnaryOp::BitNot: {
            ValueId operand = lowerExpr(*e.operand);
            ValueId allOnes = constInt(type, ~uint64_t(0), expr.span);
            return emitValue(Op::Xor, type, {operand, allOnes}, expr.span);
        }
        }
        return constInt(type, 0, expr.span);
    }

    ValueId lowerBinary(const ast::BinaryExpr& e, const ast::Expr& expr, TypeRef type) {
        if (e.op == ast::BinaryOp::LogAnd || e.op == ast::BinaryOp::LogOr)
            return lowerShortCircuit(e, expr, type);

        ValueId lhs = lowerExpr(*e.lhs);
        ValueId rhs = lowerExpr(*e.rhs);
        return applyBinary(e.op, typeOf(*e.lhs), typeOf(*e.rhs), lhs, rhs, e.opSpan);
    }

    /// `&&` / `||` via a temporary slot: the short-circuit branch skips the RHS,
    /// and mem2reg turns the slot back into a phi downstream.
    ValueId lowerShortCircuit(const ast::BinaryExpr& e, const ast::Expr& expr, TypeRef type) {
        bool isAnd = e.op == ast::BinaryOp::LogAnd;
        SlotId slot = addSlot(isAnd ? "and.tmp" : "or.tmp", type);

        ValueId lhs = lowerExpr(*e.lhs);
        ValueId addr = slotAddr(slot, expr.span);
        store(addr, lhs, type, expr.span);

        BlockId rhsBlock = newBlock();
        BlockId mergeBlock = newBlock();
        Inst branch;
        branch.op = Op::CondBr;
        branch.args = {lhs};
        branch.target0 = isAnd ? rhsBlock : mergeBlock;
        branch.target1 = isAnd ? mergeBlock : rhsBlock;
        branch.span = expr.span;
        emitTerminator(std::move(branch));

        cur_ = rhsBlock;
        ValueId rhs = lowerExpr(*e.rhs);
        ValueId rhsAddr = slotAddr(slot, expr.span);
        store(rhsAddr, rhs, type, expr.span);
        emitBr(mergeBlock, expr.span);

        cur_ = mergeBlock;
        ValueId mergeAddr = slotAddr(slot, expr.span);
        return load(mergeAddr, type, expr.span);
    }

    /// The backend sign-extends an offset to the width of a pointer, which is wrong for an
    /// unsigned one. Changes `type` to that of the result.
    ValueId widenOffset(ValueId offset, TypeRef& type, Span span) {
        using P = sema::PrimKind;
        P to;
        switch (type->prim) {
        case P::U8:
        case P::U16:
        case P::U32: to = P::Usize; break;
        case P::I8:
        case P::I16:
        case P::I32: to = P::Isize; break;
        default: return offset;
        }
        TypeRef from = type;
        type = types().prim(to);
        return cast(offset, from, type, span);
    }

    /// The two operands of a shift can have different types in Anvil, but not in MIR.
    ValueId shiftCount(ValueId count, TypeRef from, TypeRef to, Span span) {
        return from == to ? count : cast(count, from, to, span);
    }

    ValueId applyBinary(ast::BinaryOp op, TypeRef lhsType, TypeRef rhsType, ValueId lhs,
                        ValueId rhs, Span span) {
        using B = ast::BinaryOp;

        // Pointer arithmetic: p + n / p - n scale by the pointee size.
        if (lhsType->kind == sema::Type::Kind::Pointer && (op == B::Add || op == B::Sub)) {
            ValueId index = widenOffset(rhs, rhsType, span);
            if (op == B::Sub) {
                ValueId zero = constInt(rhsType, 0, span);
                index = emitValue(Op::ISub, rhsType, {zero, index}, span);
            }
            return emitValue(Op::PtrAdd, lhsType, {lhs, index}, span);
        }

        bool flt = sema::isFloat(lhsType);
        bool signd = sema::isSignedInteger(lhsType);

        switch (op) {
        case B::Add:
            return emitValue(flt ? Op::FAdd : Op::IAdd, lhsType, {lhs, rhs}, span);
        case B::Sub:
            return emitValue(flt ? Op::FSub : Op::ISub, lhsType, {lhs, rhs}, span);
        case B::Mul:
            return emitValue(flt ? Op::FMul : Op::IMul, lhsType, {lhs, rhs}, span);
        case B::Div:
            if (!flt)
                checkDivisor(rhs, rhsType, span);
            return emitValue(flt ? Op::FDiv : (signd ? Op::SDiv : Op::UDiv), lhsType,
                             {lhs, rhs}, span);
        case B::Rem:
            checkDivisor(rhs, rhsType, span);
            return emitValue(signd ? Op::SRem : Op::URem, lhsType, {lhs, rhs}, span);
        case B::BitAnd:
            return emitValue(Op::And, lhsType, {lhs, rhs}, span);
        case B::BitOr:
            return emitValue(Op::Or, lhsType, {lhs, rhs}, span);
        case B::BitXor:
            return emitValue(Op::Xor, lhsType, {lhs, rhs}, span);
        case B::Shl:
            return emitValue(Op::Shl, lhsType, {lhs, shiftCount(rhs, rhsType, lhsType, span)},
                             span);
        case B::Shr:
            return emitValue(signd ? Op::AShr : Op::LShr, lhsType,
                             {lhs, shiftCount(rhs, rhsType, lhsType, span)}, span);
        case B::Eq:
        case B::Ne:
        case B::Lt:
        case B::Le:
        case B::Gt:
        case B::Ge:
            return emitCompare(op, lhsType, lhs, rhs, span);
        default:
            break;
        }
        return constInt(lhsType, 0, span);
    }

    ValueId emitCompare(ast::BinaryOp op, TypeRef operandType, ValueId lhs, ValueId rhs,
                        Span span) {
        using B = ast::BinaryOp;
        bool flt = sema::isFloat(operandType);
        bool signd = sema::isSignedInteger(operandType);

        CmpPred pred;
        switch (op) {
        case B::Eq: pred = CmpPred::Eq; break;
        case B::Ne: pred = CmpPred::Ne; break;
        case B::Lt: pred = flt ? CmpPred::Slt : (signd ? CmpPred::Slt : CmpPred::Ult); break;
        case B::Le: pred = flt ? CmpPred::Sle : (signd ? CmpPred::Sle : CmpPred::Ule); break;
        case B::Gt: pred = flt ? CmpPred::Sgt : (signd ? CmpPred::Sgt : CmpPred::Ugt); break;
        default: pred = flt ? CmpPred::Sge : (signd ? CmpPred::Sge : CmpPred::Uge); break;
        }

        Inst inst;
        inst.op = flt ? Op::FCmp : Op::ICmp;
        inst.type = types().boolType();
        inst.result = newValue();
        inst.args = {lhs, rhs};
        inst.pred = pred;
        inst.span = span;
        return emit(std::move(inst)).result;
    }

    ValueId lowerCall(const ast::CallExpr& e, const ast::Expr& expr, TypeRef type) {
        // Direct when the callee resolved to a function symbol — a plain
        // identifier or a module-qualified name.
        const sema::Symbol* direct = nullptr;
        if (const sema::Symbol* sym = symbolOf(*e.callee)) {
            if (sym->kind == sema::Symbol::Kind::Fn)
                direct = sym;
        }

        std::vector<ValueId> args;
        ValueId calleeValue = 0;
        if (!direct)
            calleeValue = lowerExpr(*e.callee);
        for (const ast::Expr& arg : e.args) {
            TypeRef argType = typeOf(arg);
            ValueId value = lowerExpr(arg);
            if (isAggregate(argType)) {
                // Caller-copy semantics: the callee owns the pointed storage.
                SlotId copy = tempSlot("arg.tmp", argType);
                ValueId copyAddr = slotAddr(copy, arg.span);
                memCopy(copyAddr, value, argType, arg.span);
                value = copyAddr;
            }
            args.push_back(value);
        }

        if (!direct)
            checkPointer(calleeValue, typeOf(*e.callee), expr.span);
        mark(expr.span); // the arguments may have made calls of their own
        Inst inst;
        inst.op = direct ? Op::CallDirect : Op::CallIndirect;
        inst.type = type;
        // The backend needs the whole signature to type an indirect call.
        inst.auxType = direct ? nullptr : typeOf(*e.callee);
        inst.result = type->isVoid() ? 0 : newValue();
        inst.symbol = direct;
        inst.span = expr.span;
        if (!direct)
            inst.args.push_back(calleeValue);
        for (ValueId arg : args)
            inst.args.push_back(arg);
        // A void call yields ValueId 0 ("no value"); callers never read it.
        // Aggregate results are pointers to backend-provided storage (sret).
        return emit(std::move(inst)).result;
    }

    ValueId lowerCast(const ast::CastExpr& e, const ast::Expr& expr, TypeRef type) {
        TypeRef from = typeOf(*e.value);
        ValueId value = lowerExpr(*e.value);

        Inst inst;
        inst.op = Op::Cast;
        inst.type = type;
        inst.auxType = from;
        inst.result = newValue();
        inst.args = {value};
        inst.castKind = castKindFor(from, type);
        inst.span = expr.span;
        return emit(std::move(inst)).result;
    }

    static CastKind castKindFor(TypeRef from, TypeRef to) {
        using K = sema::Type::Kind;
        if (from == to)
            return CastKind::Same;

        bool fromPtr = from->kind == K::Pointer;
        bool toPtr = to->kind == K::Pointer;
        if (fromPtr && toPtr)
            return CastKind::PtrCast;
        if (fromPtr)
            return CastKind::PtrToInt;
        if (toPtr)
            return CastKind::IntToPtr;

        bool fromFloat = sema::isFloat(from);
        bool toFloat = sema::isFloat(to);
        bool fromBool = sema::isBool(from);

        if (fromFloat && toFloat)
            return to->prim == sema::PrimKind::F64 ? CastKind::FPExt : CastKind::FPTrunc;
        if (fromFloat)
            return sema::isSignedInteger(to) ? CastKind::FPToSI : CastKind::FPToUI;
        if (toFloat)
            return (fromBool || !sema::isSignedInteger(from)) ? CastKind::UIToFP
                                                              : CastKind::SIToFP;
        if (fromBool)
            return CastKind::BoolExt;
        return CastKind::IntCast;
    }

    // -----------------------------------------------------------------------
    // Expressions — addresses. For aggregate-typed subexpressions, the rvalue
    // representation already IS an address, which keeps this uniform.
    // -----------------------------------------------------------------------

    ValueId lowerAddress(const ast::Expr& expr) {
        return std::visit(
            Overloaded{
                [&](const ast::IdentExpr&) -> ValueId {
                    const sema::Symbol* sym = symbolOf(expr);
                    if (!sym)
                        return constInt(types().prim(sema::PrimKind::Usize), 0, expr.span);
                    auto it = slotOf_.find(sym);
                    if (it != slotOf_.end())
                        return slotAddr(it->second, expr.span);
                    Inst inst; // module-level variable
                    inst.op = Op::GlobalAddr;
                    inst.type = types().pointerTo(sym->type);
                    inst.result = newValue();
                    inst.symbol = sym;
                    inst.span = expr.span;
                    return emit(std::move(inst)).result;
                },
                [&](const ast::DerefExpr& e) -> ValueId {
                    ValueId pointer = lowerExpr(*e.operand); // its value IS the address
                    checkPointer(pointer, typeOf(*e.operand), expr.span);
                    return pointer;
                },
                [&](const ast::FieldExpr& e) -> ValueId {
                    // Module-qualified global: address it directly.
                    if (const sema::Symbol* sym = symbolOf(expr)) {
                        if (sym->kind == sema::Symbol::Kind::Var && sym->isGlobal) {
                            Inst inst;
                            inst.op = Op::GlobalAddr;
                            inst.type = types().pointerTo(sym->type);
                            inst.result = newValue();
                            inst.symbol = sym;
                            inst.span = expr.span;
                            return emit(std::move(inst)).result;
                        }
                    }
                    TypeRef baseType = typeOf(*e.base);
                    ValueId base = lowerExpr(*e.base); // aggregate rvalue == address
                    if (baseType->kind == sema::Type::Kind::Slice) {
                        bool isPtr = e.field == "ptr";
                        TypeRef fieldType = isPtr ? types().pointerTo(baseType->element)
                                                  : types().prim(sema::PrimKind::Usize);
                        return fieldAddr(base, baseType, isPtr ? 0 : 1, fieldType,
                                         e.fieldSpan);
                    }
                    const sema::Type::Field* info = baseType->findField(e.field);
                    if (!info)
                        return base;
                    auto index = static_cast<uint32_t>(info - baseType->fields.data());
                    return fieldAddr(base, baseType, index, info->type, e.fieldSpan);
                },
                [&](const ast::IndexExpr& e) -> ValueId {
                    return lowerIndexAddress(e, expr.span, /*allowEnd=*/false);
                },
                [&](const auto&) -> ValueId {
                    diags_.error(DiagCode::NotAssignable, expr.span,
                                 "this expression is not addressable");
                    return constInt(types().prim(sema::PrimKind::Usize), 0, expr.span);
                },
            },
            expr.node);
    }

    ValueId lowerIndexAddress(const ast::IndexExpr& e, Span span, bool allowEnd) {
        TypeRef baseType = typeOf(*e.base);
        if (baseType->kind == sema::Type::Kind::Pointer) {
            ValueId base = lowerExpr(*e.base);
            TypeRef indexType = typeOf(*e.index);
            ValueId index = lowerExpr(*e.index);
            checkPointer(base, baseType, span);
            return emitValue(Op::PtrAdd, baseType, {base, widenOffset(index, indexType, span)},
                             span);
        }
        TypeRef elemPtrType = types().pointerTo(baseType->element);
        TypeRef indexType = typeOf(*e.index);
        ValueId base = lowerExpr(*e.base); // array storage, or a slice's header
        if (baseType->kind == sema::Type::Kind::Array) {
            ValueId index = lowerExpr(*e.index);
            if (instrument_)
                checkIndex(index, indexType,
                           constInt(types().prim(sema::PrimKind::U64), baseType->arraySize, span),
                           span, allowEnd);
            return emitValue(Op::PtrAdd, elemPtrType, {base, widenOffset(index, indexType, span)},
                             span);
        }
        ValueId ptrField = fieldAddr(base, baseType, 0, elemPtrType, span);
        ValueId data = load(ptrField, elemPtrType, span);
        ValueId index = lowerExpr(*e.index);
        if (instrument_) {
            TypeRef usize = types().prim(sema::PrimKind::Usize);
            ValueId len = load(fieldAddr(base, baseType, 1, usize, span), usize, span);
            checkIndex(index, indexType,
                       cast(len, usize, types().prim(sema::PrimKind::U64), span), span,
                       allowEnd);
        }
        return emitValue(Op::PtrAdd, elemPtrType, {data, widenOffset(index, indexType, span)},
                         span);
    }

    // -----------------------------------------------------------------------
    // Checks (D-0035): nothing below emits anything unless LowerOptions::checks is set
    // -----------------------------------------------------------------------

    void findRuntime(const std::vector<const ast::SourceFile*>& files) {
        for (const ast::SourceFile* file : files) {
            if (joined(file->moduleName) != RuntimeModule)
                continue;
            runtime_.file = file;
            for (const ast::Decl& decl : file->decls) {
                if (const auto* fn = std::get_if<ast::FnDecl>(&decl.node))
                    runtime_.functions[fn->name] = declSymbol(fn);
                else if (const auto* global = std::get_if<ast::GlobalDecl>(&decl.node))
                    if (global->decl.name == "top")
                        runtime_.top = declSymbol(&global->decl);
            }
        }
        assert(runtime_.top && "checks need RuntimeModule in the program");
        runtime_.frameType = runtime_.top->type->element;
    }

    ValueId frameField(const char* name, Span span) {
        const sema::Type::Field* field = runtime_.frameType->findField(name);
        auto index = static_cast<uint32_t>(field - runtime_.frameType->fields.data());
        return fieldAddr(frame_, runtime_.frameType, index, field->type, span);
    }

    void setFrameField(const char* name, ValueId value, Span span) {
        store(frameField(name, span), value, runtime_.frameType->findField(name)->type, span);
    }

    void callRuntime(const char* name, std::vector<ValueId> args, Span span) {
        Inst inst;
        inst.op = Op::CallDirect;
        inst.type = types().voidType();
        inst.symbol = runtime_.functions.at(name);
        inst.args = std::move(args);
        inst.span = span;
        emit(std::move(inst));
    }

    ValueId topAddr(Span span) {
        Inst inst;
        inst.op = Op::GlobalAddr;
        inst.type = types().pointerTo(runtime_.top->type);
        inst.result = newValue();
        inst.symbol = runtime_.top;
        inst.span = span;
        return emit(std::move(inst)).result;
    }

    ValueId cast(ValueId value, TypeRef from, TypeRef to, Span span) {
        Inst inst;
        inst.op = Op::Cast;
        inst.type = to;
        inst.auxType = from;
        inst.result = newValue();
        inst.args = {value};
        // A function's address converts as a pointer's does.
        inst.castKind =
            from->kind == sema::Type::Kind::Fn ? CastKind::PtrToInt : castKindFor(from, to);
        inst.span = span;
        return emit(std::move(inst)).result;
    }

    void pushFrame(const ast::FnDecl& decl) {
        Span span = decl.nameSpan;
        TypeRef bytePtr = types().pointerTo(types().prim(sema::PrimKind::U8));
        auto string = [&](const std::string& text) {
            Inst inst;
            inst.op = Op::ConstString;
            inst.type = bytePtr;
            inst.result = newValue();
            inst.imm = internString(text);
            inst.span = span;
            return emit(std::move(inst)).result;
        };
        frame_ = slotAddr(addSlot("panic.frame", runtime_.frameType), span);
        setFrameField("parent", load(topAddr(span), runtime_.top->type, span), span);
        setFrameField("function", string(fn_->name), span);
        setFrameField("file", string(std::string(checks_->fileName(span.file))), span);
        store(topAddr(span), frame_, runtime_.top->type, span);
        marked_ = {};
        if (fn_->name == "main")
            callRuntime("install", {}, span);
    }

    void popFrame(Span span) {
        if (!instrument_ || terminated())
            return;
        TypeRef type = runtime_.top->type;
        ValueId parent = load(frameField("parent", span), type, span);
        store(topAddr(span), parent, type, span);
    }

    /// Records where execution is, for the trace of a panic further down.
    void mark(Span span) {
        if (!instrument_ || !span.isValid())
            return;
        LineCol at = checks_->lineCol(span.file, span.begin);
        if (markedBlock_ == cur_ && marked_ == at)
            return;
        marked_ = at;
        markedBlock_ = cur_;
        TypeRef type = types().prim(sema::PrimKind::I32);
        setFrameField("line", constInt(type, at.line, span), span);
        setFrameField("col", constInt(type, at.col, span), span);
    }

    /// Continues only if `failed` is false; otherwise calls the runtime, which does not
    /// come back.
    void failIf(ValueId failed, const char* handler, std::vector<ValueId> args, Span span) {
        // The passing block is only reached from here, so what the frame holds carries over.
        bool stillMarked = markedBlock_ == cur_;
        LineCol marked = marked_;
        BlockId failBlock = newBlock();
        BlockId okBlock = newBlock();
        Inst branch;
        branch.op = Op::CondBr;
        branch.args = {failed};
        branch.target0 = failBlock;
        branch.target1 = okBlock;
        branch.span = span;
        emitTerminator(std::move(branch));

        cur_ = failBlock;
        mark(span);
        callRuntime(handler, std::move(args), span);
        Inst end;
        end.op = Op::Unreachable;
        end.span = span;
        emitTerminator(std::move(end));

        cur_ = okBlock;
        marked_ = marked;
        markedBlock_ = stillMarked ? okBlock : failBlock;
    }

    void checkIndex(ValueId index, TypeRef indexType, ValueId len, Span span, bool allowEnd) {
        // As unsigned 64-bit numbers, negative indexes are out of bounds too.
        TypeRef u64 = types().prim(sema::PrimKind::U64);
        ValueId wide = cast(index, indexType, u64, span);
        ValueId failed = emitCompare(allowEnd ? ast::BinaryOp::Gt : ast::BinaryOp::Ge, u64, wide,
                                     len, span);
        ValueId negative = sema::isSignedInteger(indexType)
                               ? emitCompare(ast::BinaryOp::Lt, indexType, index,
                                             constInt(indexType, 0, span), span)
                               : constInt(types().boolType(), 0, span);
        failIf(failed, "index_failed", {wide, len, negative}, span);
    }

    void checkPointer(ValueId pointer, TypeRef type, Span span) {
        if (!instrument_)
            return;
        TypeRef usize = types().prim(sema::PrimKind::Usize);
        ValueId address = cast(pointer, type, usize, span);
        failIf(emitCompare(ast::BinaryOp::Eq, usize, address, constInt(usize, 0, span), span),
               "null_failed", {}, span);
    }

    void checkDivisor(ValueId divisor, TypeRef type, Span span) {
        if (!instrument_)
            return;
        failIf(emitCompare(ast::BinaryOp::Eq, type, divisor, constInt(type, 0, span), span),
               "division_failed", {}, span);
    }
};

} // namespace

Module lower(const ast::SourceFile& file, const sema::SemaResult& sema,
             DiagnosticEngine& diags) {
    return lowerProgram({&file}, sema, diags);
}

Module lowerProgram(const std::vector<const ast::SourceFile*>& files,
                    const sema::SemaResult& sema, DiagnosticEngine& diags,
                    const LowerOptions& options) {
    Module module;
    Lowerer lowerer(module, sema, diags, options);
    lowerer.run(files);
    return module;
}

} // namespace anvil::mir
