#include "anvil/mir/print.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_set>
#include <vector>

namespace anvil::mir {

namespace {

std::string opName(Op op) {
    switch (op) {
    case Op::ConstInt: return "const";
    case Op::ConstFloat: return "fconst";
    case Op::ConstString: return "str";
    case Op::IAdd: return "iadd";
    case Op::ISub: return "isub";
    case Op::IMul: return "imul";
    case Op::SDiv: return "sdiv";
    case Op::UDiv: return "udiv";
    case Op::SRem: return "srem";
    case Op::URem: return "urem";
    case Op::FAdd: return "fadd";
    case Op::FSub: return "fsub";
    case Op::FMul: return "fmul";
    case Op::FDiv: return "fdiv";
    case Op::FNeg: return "fneg";
    case Op::And: return "and";
    case Op::Or: return "or";
    case Op::Xor: return "xor";
    case Op::Shl: return "shl";
    case Op::LShr: return "lshr";
    case Op::AShr: return "ashr";
    default: return "?";
    }
}

std::string predName(CmpPred pred) {
    switch (pred) {
    case CmpPred::Eq: return "eq";
    case CmpPred::Ne: return "ne";
    case CmpPred::Slt: return "slt";
    case CmpPred::Sle: return "sle";
    case CmpPred::Sgt: return "sgt";
    case CmpPred::Sge: return "sge";
    case CmpPred::Ult: return "ult";
    case CmpPred::Ule: return "ule";
    case CmpPred::Ugt: return "ugt";
    case CmpPred::Uge: return "uge";
    }
    return "?";
}

std::string castName(CastKind kind) {
    switch (kind) {
    case CastKind::Same: return "same";
    case CastKind::IntCast: return "int";
    case CastKind::BoolExt: return "boolext";
    case CastKind::FPExt: return "fpext";
    case CastKind::FPTrunc: return "fptrunc";
    case CastKind::SIToFP: return "sitofp";
    case CastKind::UIToFP: return "uitofp";
    case CastKind::FPToSI: return "fptosi";
    case CastKind::FPToUI: return "fptoui";
    case CastKind::PtrToInt: return "ptrtoint";
    case CastKind::IntToPtr: return "inttoptr";
    case CastKind::PtrCast: return "ptrcast";
    }
    return "?";
}

std::string typeSuffix(TypeRef type) { return type ? sema::typeToString(type) : "?"; }

/// The fewest digits, from six up, that read back as the same value (D-0045). 17 always do.
std::string fmtFloat(double value) {
    char buf[64];
    for (int digits = 6; digits <= 17; ++digits) {
        std::snprintf(buf, sizeof buf, "%.*g", digits, value);
        if (std::strtod(buf, nullptr) == value)
            break;
    }
    return buf;
}

std::string symName(const sema::Symbol* symbol) {
    return symbol->linkName.empty() ? symbol->name : symbol->linkName;
}

void printInst(std::string& out, const Inst& inst) {
    auto v = [](ValueId id) { return "v" + std::to_string(id); };
    auto args = [&](size_t from = 0) {
        std::string s;
        for (size_t i = from; i < inst.args.size(); ++i) {
            if (i > from)
                s += ", ";
            s += v(inst.args[i]);
        }
        return s;
    };

    out += "  ";
    switch (inst.op) {
    case Op::ConstInt:
        out += v(inst.result) + " = const." + typeSuffix(inst.type) + " " +
               std::to_string(inst.imm);
        break;
    case Op::ConstFloat:
        out += v(inst.result) + " = fconst." + typeSuffix(inst.type) + " " + fmtFloat(inst.fimm);
        break;
    case Op::ConstString:
        out += v(inst.result) + " = str s" + std::to_string(inst.imm);
        break;
    case Op::IAdd:
    case Op::ISub:
    case Op::IMul:
    case Op::SDiv:
    case Op::UDiv:
    case Op::SRem:
    case Op::URem:
    case Op::FAdd:
    case Op::FSub:
    case Op::FMul:
    case Op::FDiv:
    case Op::And:
    case Op::Or:
    case Op::Xor:
    case Op::Shl:
    case Op::LShr:
    case Op::AShr:
        out += v(inst.result) + " = " + opName(inst.op) + "." + typeSuffix(inst.type) + " " +
               args();
        break;
    case Op::FNeg:
        out += v(inst.result) + " = fneg." + typeSuffix(inst.type) + " " + args();
        break;
    case Op::ICmp:
        out += v(inst.result) + " = icmp." + predName(inst.pred) + " " + args();
        break;
    case Op::FCmp:
        out += v(inst.result) + " = fcmp." + predName(inst.pred) + " " + args();
        break;
    case Op::Cast:
        out += v(inst.result) + " = cast." + castName(inst.castKind) + "." +
               typeSuffix(inst.type) + " " + args();
        // `int` is the one kind whose result depends on the source type: widths
        // are only known to a backend, so it picks trunc/sext/zext, and the
        // extension follows the SOURCE signedness. Recording it keeps the text
        // complete (D-0027); the other kinds derive entirely from the target.
        if (inst.castKind == CastKind::IntCast)
            out += ", " + typeSuffix(inst.auxType);
        break;
    case Op::SlotAddr:
        out += v(inst.result) + " = slotaddr %" + std::to_string(inst.imm);
        break;
    case Op::GlobalAddr:
        out += v(inst.result) + " = globaladdr @" + symName(inst.symbol);
        break;
    case Op::FnAddr:
        out += v(inst.result) + " = fnaddr @" + symName(inst.symbol);
        break;
    case Op::Load:
        out += v(inst.result) + " = load." + typeSuffix(inst.type) + " " + args();
        break;
    case Op::Store:
        out += "store " + args();
        break;
    case Op::PtrAdd:
        // The pointer type, because the backend scales the index by its
        // element and nothing else in the line carries it (D-0028).
        out += v(inst.result) + " = ptradd." + typeSuffix(inst.type) + " " + args();
        break;
    case Op::FieldAddr:
        out += v(inst.result) + " = fieldaddr " + args() + ", " +
               sema::typeToString(inst.auxType) + "." + std::to_string(inst.imm);
        break;
    case Op::MemCopy:
        out += "memcopy." + typeSuffix(inst.type) + " " + args();
        break;
    case Op::MemZero:
        out += "memzero." + typeSuffix(inst.type) + " " + args();
        break;
    case Op::SizeOf:
        out += v(inst.result) + " = sizeof " + sema::typeToString(inst.auxType);
        break;
    case Op::CallDirect:
        if (inst.result)
            out += v(inst.result) + " = ";
        out += "call @" + symName(inst.symbol) + "(" + args() + ")";
        break;
    case Op::CallIndirect:
        if (inst.result)
            out += v(inst.result) + " = ";
        // The callee is a value, so its signature is not recoverable from the
        // operands the way a direct call's is from its symbol (D-0027).
        out += "calli " + v(inst.args[0]) + "(" + args(1) + "), " +
               typeSuffix(inst.auxType);
        break;
    case Op::Br:
        out += "br b" + std::to_string(inst.target0);
        break;
    case Op::CondBr:
        out += "condbr " + v(inst.args[0]) + ", b" + std::to_string(inst.target0) + ", b" +
               std::to_string(inst.target1);
        break;
    case Op::Ret:
        out += "ret " + v(inst.args[0]);
        break;
    case Op::RetVoid:
        out += "ret";
        break;
    case Op::Unreachable:
        out += "unreachable";
        break;
    }
    out += "\n";
}

} // namespace

std::string print(const Function& function) {
    std::string out;
    const sema::Type* fnType = function.type;
    out += function.isExtern ? "extern fn @" : "fn @";
    out += function.name + "(";
    for (size_t i = 0; i < fnType->fnParams.size(); ++i) {
        if (i > 0)
            out += ", ";
        out += sema::typeToString(fnType->fnParams[i]);
    }
    out += ")";
    if (!fnType->fnReturn->isVoid())
        out += " -> " + sema::typeToString(fnType->fnReturn);
    if (function.isExtern) {
        out += "\n";
        return out;
    }
    out += " {\n";
    for (size_t i = 0; i < function.slots.size(); ++i) {
        out += "  slot %" + std::to_string(i) + ": " + sema::typeToString(function.slots[i].type);
        if (!function.slots[i].name.empty())
            out += " ; " + function.slots[i].name;
        if (i < function.numParams)
            out += " (param)";
        out += "\n";
    }
    for (const Block& block : function.blocks) {
        out += "b" + std::to_string(block.id) + ":\n";
        for (const Inst& inst : block.insts)
            printInst(out, inst);
    }
    out += "}\n";
    return out;
}

/// Collects every nominal (struct/choice) type the module refers to, in a
/// deterministic first-encounter order.
///
/// A struct or choice prints as just its name, so the instruction text alone
/// cannot describe its layout. The `type` section makes the dump a complete
/// serialization -- enough to rebuild the module and hand it to a backend
/// (D-0026). Structural types (pointers, arrays, slices, function types) need
/// no declaration: their printed form already spells them out.
class NominalTypeCollector {
public:
    void walk(const Module& module) {
        for (const GlobalVar& g : module.globals)
            visit(g.type);
        for (const Function& fn : module.functions) {
            visit(fn.type);
            for (const Slot& slot : fn.slots)
                visit(slot.type);
            for (const Block& block : fn.blocks)
                for (const Inst& inst : block.insts) {
                    visit(inst.type);
                    visit(inst.auxType);
                }
        }
    }

    const std::vector<TypeRef>& ordered() const { return ordered_; }

private:
    void visit(TypeRef type) {
        if (!type || !seen_.insert(type).second)
            return;
        using K = sema::Type::Kind;
        switch (type->kind) {
        case K::Pointer:
        case K::Array:
        case K::Slice:
            visit(type->element);
            return;
        case K::Fn:
            for (TypeRef param : type->fnParams)
                visit(param);
            visit(type->fnReturn);
            return;
        case K::Struct:
            // Recorded before its fields are visited, so a struct that reaches
            // itself through a pointer terminates.
            ordered_.push_back(type);
            for (const sema::Type::Field& field : type->fields)
                visit(field.type);
            return;
        case K::Choice:
            ordered_.push_back(type);
            for (const sema::Type::Case& c : type->cases)
                for (const sema::Type::Field& field : c.fields)
                    visit(field.type);
            return;
        default:
            return;
        }
    }

    std::unordered_set<TypeRef> seen_;
    std::vector<TypeRef> ordered_;
};

/// `type @Shape = struct { f32, f32 }` / `type @Maybe = choice { Some(i32), None() }`
///
/// Field names are deliberately absent: MIR addresses fields positionally, so
/// a name would be surface the backend cannot use. Case names stay, because
/// they make the tag order legible and tie each case to its payload struct.
std::string printTypeDecl(TypeRef type) {
    std::string out = "type @" + type->name + " = ";
    if (type->kind == sema::Type::Kind::Struct) {
        out += "struct {";
        for (size_t i = 0; i < type->fields.size(); ++i)
            out += (i ? ", " : " ") + sema::typeToString(type->fields[i].type);
        out += type->fields.empty() ? "}" : " }";
        return out + "\n";
    }
    out += "choice {";
    for (size_t i = 0; i < type->cases.size(); ++i) {
        const sema::Type::Case& c = type->cases[i];
        out += (i ? ", " : " ") + c.name + "(";
        for (size_t f = 0; f < c.fields.size(); ++f)
            out += (f ? ", " : "") + sema::typeToString(c.fields[f].type);
        out += ")";
    }
    out += type->cases.empty() ? "}" : " }";
    return out + "\n";
}

std::string print(const Module& module) {
    std::string out = "module " + module.name + "\n";
    NominalTypeCollector collector;
    collector.walk(module);
    for (TypeRef type : collector.ordered())
        out += printTypeDecl(type);
    for (size_t i = 0; i < module.strings.size(); ++i) {
        out += "str s" + std::to_string(i) + " = \"";
        for (char c : module.strings[i]) {
            if (c == '\n')
                out += "\\n";
            else if (c == '\\')
                out += "\\\\";
            else if (c == '"')
                out += "\\\"";
            else if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\x%02X", static_cast<unsigned char>(c));
                out += buf;
            } else
                out += c;
        }
        out += "\"\n";
    }
    for (const GlobalVar& g : module.globals) {
        out += "global @" + g.name + ": " + sema::typeToString(g.type) + " = " +
               (g.initIsFloat ? fmtFloat(g.initFloat) : std::to_string(g.initInt)) + "\n";
    }
    for (const Function& fn : module.functions)
        out += print(fn);
    return out;
}

} // namespace anvil::mir
