#include "anvil/mir/print.hpp"

#include <cstdio>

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

std::string fmtFloat(double value) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%g", value);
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
        out += v(inst.result) + " = ptradd " + args();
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
        out += "calli " + v(inst.args[0]) + "(" + args(1) + ")";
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

std::string print(const Module& module) {
    std::string out = "module " + module.name + "\n";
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
