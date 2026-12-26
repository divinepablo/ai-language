#pragma once

// Anvil's mid-level IR (D-0013): a target-independent, non-SSA, register-based
// three-address form. Functions hold zero-initialized stack slots (locals and
// spilled parameters) plus basic blocks of typed instructions; virtual
// registers are single-assignment per instruction but memory traffic goes
// through explicit Load/Store, so no phi nodes are needed. This maps 1:1 onto
// LLVM IR (mem2reg recovers SSA), and is the portability seam: backends consume
// only this module (plus the interned sema type graph it references).
//
// usize/isize stay symbolic here; only a backend, given a target triple,
// decides their width.
//
// Aggregate value convention (D-0017): a virtual register whose type is an
// aggregate (struct, choice, array, slice) holds a POINTER to storage, never
// the bytes themselves. Aggregates move with MemCopy, are cleared with
// MemZero, and their members are addressed with FieldAddr/PtrAdd. Calls follow
// caller-copy semantics: the caller passes a pointer to a fresh copy the
// callee then owns, and aggregate returns write through a hidden result
// pointer supplied by the backend (sret-style).

#include "anvil/sema/sema.hpp"
#include "anvil/sema/type.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace anvil::mir {

using TypeRef = const sema::Type*;

/// Virtual register id. 0 is "none"; ids are unique within a function.
using ValueId = uint32_t;
/// Basic block id, unique within a function; 0 is the entry block.
using BlockId = uint32_t;
/// Stack slot index within a function.
using SlotId = uint32_t;

enum class Op : uint8_t {
    // Constants (result + type + immediate)
    ConstInt,    // imm = value bits (bool: 0/1, chars: code unit)
    ConstFloat,  // fimm
    ConstString, // imm = index into Module::strings; type ^u8 (NUL appended by backend)

    // Integer arithmetic (both operands and result share `type`)
    IAdd, ISub, IMul, SDiv, UDiv, SRem, URem,
    // Float arithmetic
    FAdd, FSub, FMul, FDiv, FNeg,
    // Bitwise (integers; shift amounts are pre-cast to the operand type)
    And, Or, Xor, Shl, LShr, AShr,

    ICmp, // pred; operands integer/pointer/bool; result bool
    FCmp, // pred; operands float; result bool

    Cast, // castKind; args[0] -> type

    // Memory
    SlotAddr,   // imm = slot index; result: pointer to slot type
    GlobalAddr, // symbol = global variable; result: pointer to its type
    FnAddr,     // symbol = function; result: fn-pointer value
    Load,       // args[0] = address; result: `type`
    Store,      // args[0] = address, args[1] = value; no result
    PtrAdd,     // args[0] = pointer, args[1] = integer index (element-scaled);
                // `type` = the pointer type; imm unused
    FieldAddr,  // args[0] = aggregate address; imm = member index;
                // auxType = the aggregate type (struct or slice);
                // `type` = pointer to the member type
    MemCopy,    // args[0] = dst, args[1] = src; `type` = the copied type
    MemZero,    // args[0] = ptr; `type` = the type whose bytes are zeroed
    SizeOf,     // auxType = the measured type; `type` = usize. Stays symbolic
                // here: only a backend holding a data layout knows the value.

    // Calls
    CallDirect,   // symbol = function; args = call args; type = return (Void => no result)
    CallIndirect, // args[0] = fn-pointer value, args[1..] = call args

    // Terminators
    Br,          // target0
    CondBr,      // args[0] = bool condition; target0 = then, target1 = else
    Ret,         // args[0]
    RetVoid,
    Unreachable, // dangling merge blocks after fully-returning control flow
};

enum class CmpPred : uint8_t { Eq, Ne, Slt, Sle, Sgt, Sge, Ult, Ule, Ugt, Uge };
enum class CastKind : uint8_t {
    Same,    // representation identical; value copies through
    IntCast, // int -> int; the backend picks trunc/sext/zext once target widths
             // are known (usize/isize are symbolic here); extension follows the
             // SOURCE type's signedness (auxType)
    BoolExt, // bool -> wider integer (zero-extend)
    FPExt, FPTrunc,
    SIToFP, UIToFP, FPToSI, FPToUI,
    PtrToInt, IntToPtr, PtrCast,
};

struct Inst {
    Op op;
    TypeRef type = nullptr; // result type (or operand type for Store/branches: null)
    ValueId result = 0;     // 0 when the instruction produces no value
    std::vector<ValueId> args;
    uint64_t imm = 0;
    double fimm = 0.0;
    CmpPred pred = CmpPred::Eq;
    CastKind castKind = CastKind::Same;
    TypeRef auxType = nullptr;            // Cast: the source type
    const sema::Symbol* symbol = nullptr; // CallDirect/GlobalAddr/FnAddr
    BlockId target0 = 0;
    BlockId target1 = 0;
    Span span; // for backend-level diagnostics / future debug info
};

struct Block {
    BlockId id = 0;
    std::vector<Inst> insts; // non-empty in complete functions; last is a terminator
};

struct Slot {
    std::string name; // for MIR dumps and debug info; compiler temporaries contain a '.'
    TypeRef type = nullptr;
    Span span;  // the declaration
    Span scope; // the source in which the name means this slot
};

struct Function {
    std::string name;
    const sema::Symbol* symbol = nullptr;
    TypeRef type = nullptr; // sema Fn type
    bool isExtern = false;
    uint32_t numParams = 0;          // slots [0, numParams) receive argument values
    std::vector<Slot> slots;         // all slots are zero-initialized at entry
    std::vector<Block> blocks;       // empty for extern; blocks[0] is entry
    uint32_t numValues = 1;          // next unused ValueId
};

struct GlobalVar {
    std::string name;
    const sema::Symbol* symbol = nullptr;
    TypeRef type = nullptr;
    bool initIsFloat = false;
    uint64_t initInt = 0; // bits/value; zero when no initializer
    double initFloat = 0.0;
    bool isExtern = false; // defined by an earlier module of a JIT session
};

struct Module {
    std::string name;
    std::vector<GlobalVar> globals;
    std::vector<Function> functions; // extern declarations included
    std::vector<std::string> strings;
    std::vector<FileID> files; // the program's sources, which spans point into
};

} // namespace anvil::mir
