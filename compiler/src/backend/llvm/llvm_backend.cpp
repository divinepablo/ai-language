// The LLVM backend: the ONLY translation unit permitted to include LLVM
// headers (ARCHITECTURE.md invariant 1, D-0002). It consumes mir::Module and
// emits object/assembly/IR through TargetMachine.
//
// API notes verified against LLVM 22.1.5 headers: createTargetMachine and
// Module::setTargetTriple take llvm::Triple (not StringRef), and optimization
// runs on the new pass manager via PassBuilder.

#include "anvil/backend/backend.hpp"
#include "anvil/backend/llvm/llvm_backend.hpp"

#include "debug_info.hpp"
#include "emit.hpp"

#include <llvm/ADT/SmallVector.h>
#include <llvm/Analysis/CGSCCPassManager.h>
#include <llvm/Analysis/LoopAnalysisManager.h>
#include <llvm/Config/llvm-config.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Verifier.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>

#include <algorithm>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace anvil::backend {

namespace {

using anvil::mir::CastKind;
using anvil::mir::CmpPred;
using anvil::mir::Op;

class ModuleEmitter {
public:
    /// The data layout and triple are applied before any translation happens:
    /// usize/isize and pointer sizes are read back out of them.
    ModuleEmitter(const mir::Module& module, llvm::LLVMContext& context,
                  const IRTarget& target)
        : mir_(module), ctx_(context),
          llvmModule_(std::make_unique<llvm::Module>(module.name, context)), builder_(context) {
        llvmModule_->setDataLayout(target.layout);
        llvmModule_->setTargetTriple(target.triple);
        // Without a function that has a source position there is nothing to describe.
        auto rooted = std::find_if(module.functions.begin(), module.functions.end(),
                                   [](const mir::Function& fn) {
                                       return !fn.isExtern && fn.symbol->span.isValid();
                                   });
        if (target.debugSources && rooted != module.functions.end())
            debug_ = std::make_unique<DebugInfo>(
                *llvmModule_, *target.debugSources, rooted->symbol->span, target.optimized,
                [this](mir::TypeRef type) { return llvmType(type); });
    }

    std::unique_ptr<llvm::Module> release() { return std::move(llvmModule_); }

    bool build(std::string& error) {
        for (const mir::GlobalVar& g : mir_.globals)
            declareGlobal(g);
        for (const mir::Function& fn : mir_.functions)
            declareFunction(fn);
        for (const mir::Function& fn : mir_.functions) {
            if (!fn.isExtern)
                defineFunction(fn);
        }
        if (debug_)
            debug_->finish();

        std::string verifyError;
        llvm::raw_string_ostream stream(verifyError);
        if (llvm::verifyModule(*llvmModule_, &stream)) {
            stream.flush();
            error = "generated LLVM IR failed verification:\n" + verifyError;
            return false;
        }
        return true;
    }

private:
    const mir::Module& mir_;
    llvm::LLVMContext& ctx_;
    std::unique_ptr<llvm::Module> llvmModule_;
    llvm::IRBuilder<> builder_;
    std::unique_ptr<DebugInfo> debug_; // null when not wanted

    std::unordered_map<const sema::Symbol*, llvm::Function*> functions_;
    std::unordered_map<const sema::Symbol*, llvm::GlobalVariable*> globals_;
    std::unordered_map<const sema::Type*, llvm::Type*> typeCache_;
    std::unordered_map<mir::ValueId, llvm::Value*> values_;
    std::vector<llvm::Value*> slots_; // allocas, or incoming pointers for aggregate params
    std::vector<llvm::BasicBlock*> blocks_;
    mir::TypeRef returnType_ = nullptr; // the function being defined
    llvm::Function* currentFunction_ = nullptr;
    llvm::Value* sretArg_ = nullptr; // hidden result pointer, when returning an aggregate

    static bool isAggregate(mir::TypeRef type) {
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

    // -----------------------------------------------------------------------
    // Type translation
    // -----------------------------------------------------------------------

    llvm::Type* llvmType(mir::TypeRef type) {
        auto cached = typeCache_.find(type);
        if (cached != typeCache_.end())
            return cached->second;
        llvm::Type* translated = translateType(type);
        typeCache_[type] = translated;
        return translated;
    }

    llvm::Type* translateType(mir::TypeRef type) {
        using K = sema::Type::Kind;
        switch (type->kind) {
        case K::Struct: {
            // Create-then-fill so self-referential structs (through pointers)
            // terminate.
            llvm::StructType* structTy = llvm::StructType::create(ctx_, type->name);
            typeCache_[type] = structTy;
            std::vector<llvm::Type*> fields;
            fields.reserve(type->fields.size());
            for (const sema::Type::Field& field : type->fields)
                fields.push_back(llvmType(field.type));
            structTy->setBody(fields);
            return structTy;
        }
        case K::Array:
            return llvm::ArrayType::get(llvmType(type->element), type->arraySize);
        case K::Slice:
            // {data pointer, length} — the header every slice/str value carries.
            return llvm::StructType::get(
                ctx_, {llvm::PointerType::get(ctx_, 0),
                       builder_.getIntNTy(llvmModule_->getDataLayout().getPointerSizeInBits())});
        case K::Choice: {
            // {tag, payload}: i32 tag, payload as i64 words for 8-alignment.
            uint64_t maxPayload = 0;
            for (const sema::Type::Case& c : type->cases) {
                if (c.fields.empty())
                    continue;
                std::vector<llvm::Type*> fields;
                for (const sema::Type::Field& field : c.fields)
                    fields.push_back(llvmType(field.type));
                llvm::StructType* payload = llvm::StructType::get(ctx_, fields);
                maxPayload = std::max(
                    maxPayload, llvmModule_->getDataLayout().getTypeAllocSize(payload).getFixedValue());
            }
            uint64_t words = (maxPayload + 7) / 8;
            std::vector<llvm::Type*> parts{llvm::Type::getInt32Ty(ctx_)};
            if (words > 0)
                parts.push_back(llvm::ArrayType::get(llvm::Type::getInt64Ty(ctx_), words));
            llvm::StructType* structTy = llvm::StructType::create(ctx_, parts, type->name);
            return structTy;
        }
        case K::Prim:
            switch (type->prim) {
            case sema::PrimKind::I8:
            case sema::PrimKind::U8:
                return llvm::Type::getInt8Ty(ctx_);
            case sema::PrimKind::I16:
            case sema::PrimKind::U16:
                return llvm::Type::getInt16Ty(ctx_);
            case sema::PrimKind::I32:
            case sema::PrimKind::U32:
                return llvm::Type::getInt32Ty(ctx_);
            case sema::PrimKind::I64:
            case sema::PrimKind::U64:
                return llvm::Type::getInt64Ty(ctx_);
            case sema::PrimKind::Usize:
            case sema::PrimKind::Isize:
                // The one place where the symbolic pointer-width type becomes
                // concrete: the data layout of the chosen target decides.
                return builder_.getIntNTy(llvmModule_->getDataLayout().getPointerSizeInBits());
            case sema::PrimKind::F32:
                return llvm::Type::getFloatTy(ctx_);
            case sema::PrimKind::F64:
                return llvm::Type::getDoubleTy(ctx_);
            case sema::PrimKind::Bool:
                return llvm::Type::getInt1Ty(ctx_);
            }
            return llvm::Type::getInt32Ty(ctx_);
        case K::Pointer:
            return llvm::PointerType::get(ctx_, 0); // opaque pointers
        case K::Fn:
            return llvm::PointerType::get(ctx_, 0);
        case K::Void:
            return llvm::Type::getVoidTy(ctx_);
        default:
            return llvm::Type::getInt32Ty(ctx_);
        }
    }

    /// Anvil's internal convention for aggregates (D-0017): aggregate
    /// parameters arrive as pointers to caller-made copies, and aggregate
    /// returns go through a hidden leading result pointer (sret-style).
    /// Sema forbids aggregates in extern signatures, so C FFI is unaffected.
    llvm::FunctionType* llvmFnType(mir::TypeRef type) {
        std::vector<llvm::Type*> params;
        params.reserve(type->fnParams.size() + 1);
        bool sret = isAggregate(type->fnReturn);
        if (sret)
            params.push_back(llvm::PointerType::get(ctx_, 0));
        for (mir::TypeRef param : type->fnParams)
            params.push_back(isAggregate(param) ? llvm::PointerType::get(ctx_, 0)
                                                : llvmType(param));
        llvm::Type* ret = sret ? llvm::Type::getVoidTy(ctx_) : llvmType(type->fnReturn);
        return llvm::FunctionType::get(ret, params, /*isVarArg=*/false);
    }

    uint64_t sizeOf(mir::TypeRef type) {
        return llvmModule_->getDataLayout().getTypeAllocSize(llvmType(type)).getFixedValue();
    }

    llvm::Align alignOf(mir::TypeRef type) {
        return llvmModule_->getDataLayout().getABITypeAlign(llvmType(type));
    }

    /// Allocas belong in the entry block: a mid-loop alloca would reserve new
    /// stack on every iteration.
    llvm::Value* entryAlloca(llvm::Type* type, const char* name) {
        llvm::BasicBlock& entry = currentFunction_->getEntryBlock();
        llvm::IRBuilder<> entryBuilder(&entry, entry.begin());
        return entryBuilder.CreateAlloca(type, nullptr, name);
    }

    // -----------------------------------------------------------------------
    // Declarations
    // -----------------------------------------------------------------------

    void declareGlobal(const mir::GlobalVar& g) {
        llvm::Type* type = llvmType(g.type);
        llvm::Constant* init = nullptr;
        if (isAggregate(g.type) || g.type->kind == sema::Type::Kind::Pointer ||
            g.type->kind == sema::Type::Kind::Fn)
            init = llvm::Constant::getNullValue(type); // sema enforces zero-init here
        else if (sema::isFloat(g.type))
            init = llvm::ConstantFP::get(type, g.initIsFloat ? g.initFloat
                                                             : static_cast<double>(g.initInt));
        else
            init = llvm::ConstantInt::get(type, g.initInt, /*IsSigned=*/false);

        auto* var = new llvm::GlobalVariable(*llvmModule_, type, /*isConstant=*/false,
                                             llvm::GlobalValue::ExternalLinkage,
                                             g.isExtern ? nullptr : init, g.name);
        globals_[g.symbol] = var;
        if (debug_ && !g.isExtern)
            debug_->global(g, var);
    }

    void declareFunction(const mir::Function& fn) {
        // Several modules may declare the same extern (putchar, malloc, ...);
        // they must share one LLVM declaration or later ones get renamed.
        if (fn.isExtern) {
            if (llvm::Function* existing = llvmModule_->getFunction(fn.name)) {
                functions_[fn.symbol] = existing;
                return;
            }
        }
        llvm::Function* function =
            llvm::Function::Create(llvmFnType(fn.type), llvm::GlobalValue::ExternalLinkage,
                                   fn.name, llvmModule_.get());
        // Anvil's ABI is the platform C ABI (charter §6.1): plain C calling
        // convention everywhere, which is what makes libc FFI work unchanged.
        function->setCallingConv(llvm::CallingConv::C);
        functions_[fn.symbol] = function;
    }

    // -----------------------------------------------------------------------
    // Function bodies
    // -----------------------------------------------------------------------

    void defineFunction(const mir::Function& fn) {
        llvm::Function* function = functions_[fn.symbol];
        currentFunction_ = function;
        values_.clear();
        slots_.clear();
        blocks_.clear();

        bool sret = isAggregate(fn.type->fnReturn);
        sretArg_ = sret ? function->getArg(0) : nullptr;
        // `ret` carries the returned type too, but the signature is the single
        // source of truth -- and the one a module read from MIR text has, since
        // "ret v1" records no type (D-0028).
        returnType_ = fn.type->fnReturn;
        unsigned argBase = sret ? 1 : 0;

        for (const mir::Block& block : fn.blocks)
            blocks_.push_back(llvm::BasicBlock::Create(ctx_, "b" + std::to_string(block.id),
                                                       function));

        builder_.SetInsertPoint(blocks_[0]);
        if (debug_)
            debug_->beginFunction(fn, function, builder_);
        for (uint32_t i = 0; i < fn.slots.size(); ++i) {
            const mir::Slot& slot = fn.slots[i];
            // Aggregate parameters: the caller passed a pointer to a copy the
            // callee owns; that storage IS the parameter slot.
            if (i < fn.numParams && isAggregate(slot.type)) {
                llvm::Argument* incoming = function->getArg(argBase + i);
                slots_.push_back(incoming);
                if (debug_) {
                    // Keep the address in memory, where a debugger can still find it once
                    // the register has been reused.
                    llvm::Value* home = builder_.CreateAlloca(incoming->getType(), nullptr,
                                                              slot.name + ".addr");
                    builder_.CreateStore(incoming, home);
                    debug_->variable(fn, i, home, /*indirect=*/true, builder_);
                }
                continue;
            }
            llvm::Type* type = llvmType(slot.type);
            llvm::Value* alloca = builder_.CreateAlloca(type, nullptr, slot.name);
            slots_.push_back(alloca);
            // Every slot starts zeroed (D-0007); scalar parameter slots are
            // then overwritten with the incoming argument below.
            builder_.CreateStore(llvm::Constant::getNullValue(type), alloca);
            if (debug_)
                debug_->variable(fn, i, alloca, /*indirect=*/false, builder_);
        }
        for (uint32_t i = 0; i < fn.numParams; ++i) {
            if (!isAggregate(fn.slots[i].type))
                builder_.CreateStore(function->getArg(argBase + i), slots_[i]);
        }

        for (const mir::Block& block : fn.blocks) {
            builder_.SetInsertPoint(blocks_[block.id]);
            for (const mir::Inst& inst : block.insts) {
                if (debug_)
                    debug_->at(inst.span, builder_);
                emitInst(inst);
            }
        }
    }

    llvm::Value* value(mir::ValueId id) {
        auto it = values_.find(id);
        return it == values_.end() ? nullptr : it->second;
    }

    void emitInst(const mir::Inst& inst) {
        switch (inst.op) {
        case Op::ConstInt: {
            llvm::Type* type = llvmType(inst.type);
            // An integer literal where a float is expected keeps its form in MIR.
            values_[inst.result] =
                type->isFloatingPointTy()
                    ? static_cast<llvm::Constant*>(
                          llvm::ConstantFP::get(type, static_cast<double>(inst.imm)))
                    : llvm::ConstantInt::get(type, inst.imm, /*IsSigned=*/false);
            return;
        }
        case Op::ConstFloat:
            values_[inst.result] = llvm::ConstantFP::get(llvmType(inst.type), inst.fimm);
            return;
        case Op::ConstString: {
            // Interim string representation (D-0012): a NUL-terminated ^u8, so
            // literals pass straight to C functions.
            llvm::Constant* str = builder_.CreateGlobalString(
                mir_.strings[static_cast<size_t>(inst.imm)], ".str", 0, llvmModule_.get());
            values_[inst.result] = str;
            return;
        }
        case Op::IAdd:
            values_[inst.result] = builder_.CreateAdd(arg(inst, 0), arg(inst, 1));
            return;
        case Op::ISub:
            values_[inst.result] = builder_.CreateSub(arg(inst, 0), arg(inst, 1));
            return;
        case Op::IMul:
            values_[inst.result] = builder_.CreateMul(arg(inst, 0), arg(inst, 1));
            return;
        case Op::SDiv:
            values_[inst.result] = builder_.CreateSDiv(arg(inst, 0), arg(inst, 1));
            return;
        case Op::UDiv:
            values_[inst.result] = builder_.CreateUDiv(arg(inst, 0), arg(inst, 1));
            return;
        case Op::SRem:
            values_[inst.result] = builder_.CreateSRem(arg(inst, 0), arg(inst, 1));
            return;
        case Op::URem:
            values_[inst.result] = builder_.CreateURem(arg(inst, 0), arg(inst, 1));
            return;
        case Op::FAdd:
            values_[inst.result] = builder_.CreateFAdd(arg(inst, 0), arg(inst, 1));
            return;
        case Op::FSub:
            values_[inst.result] = builder_.CreateFSub(arg(inst, 0), arg(inst, 1));
            return;
        case Op::FMul:
            values_[inst.result] = builder_.CreateFMul(arg(inst, 0), arg(inst, 1));
            return;
        case Op::FDiv:
            values_[inst.result] = builder_.CreateFDiv(arg(inst, 0), arg(inst, 1));
            return;
        case Op::FNeg:
            values_[inst.result] = builder_.CreateFNeg(arg(inst, 0));
            return;
        case Op::And:
            values_[inst.result] = builder_.CreateAnd(arg(inst, 0), arg(inst, 1));
            return;
        case Op::Or:
            values_[inst.result] = builder_.CreateOr(arg(inst, 0), arg(inst, 1));
            return;
        case Op::Xor:
            values_[inst.result] = builder_.CreateXor(arg(inst, 0), arg(inst, 1));
            return;
        case Op::Shl:
            values_[inst.result] = builder_.CreateShl(arg(inst, 0), arg(inst, 1));
            return;
        case Op::LShr:
            values_[inst.result] = builder_.CreateLShr(arg(inst, 0), arg(inst, 1));
            return;
        case Op::AShr:
            values_[inst.result] = builder_.CreateAShr(arg(inst, 0), arg(inst, 1));
            return;
        case Op::ICmp:
            values_[inst.result] =
                builder_.CreateICmp(intPredicate(inst.pred), arg(inst, 0), arg(inst, 1));
            return;
        case Op::FCmp:
            values_[inst.result] =
                builder_.CreateFCmp(floatPredicate(inst.pred), arg(inst, 0), arg(inst, 1));
            return;
        case Op::Cast:
            values_[inst.result] = emitCast(inst);
            return;
        case Op::SlotAddr:
            values_[inst.result] = slots_[static_cast<size_t>(inst.imm)];
            return;
        case Op::GlobalAddr:
            values_[inst.result] = globals_[inst.symbol];
            return;
        case Op::FnAddr:
            values_[inst.result] = functions_[inst.symbol];
            return;
        case Op::Load:
            values_[inst.result] = builder_.CreateLoad(llvmType(inst.type), arg(inst, 0));
            return;
        case Op::Store:
            // A stack overflow can strike while a function fills in its panic frame, and the
            // signal handler then follows std.panic.top. It must not name a frame that is not
            // written yet, so nothing may be moved past this store. Costs no instruction.
            if (arg(inst, 0)->getName() == "std.panic.top")
                builder_.CreateFence(llvm::AtomicOrdering::Release, llvm::SyncScope::SingleThread);
            builder_.CreateStore(arg(inst, 1), arg(inst, 0));
            return;
        case Op::PtrAdd: {
            llvm::Type* elementType = llvmType(inst.type->element);
            values_[inst.result] =
                builder_.CreateGEP(elementType, arg(inst, 0), {arg(inst, 1)});
            return;
        }
        case Op::FieldAddr: {
            llvm::Type* aggregateType = llvmType(inst.auxType);
            values_[inst.result] = builder_.CreateStructGEP(
                aggregateType, arg(inst, 0), static_cast<unsigned>(inst.imm));
            return;
        }
        case Op::MemCopy:
            builder_.CreateMemCpy(arg(inst, 0), alignOf(inst.type), arg(inst, 1),
                                  alignOf(inst.type), builder_.getInt64(sizeOf(inst.type)));
            return;
        case Op::MemZero:
            builder_.CreateMemSet(arg(inst, 0), builder_.getInt8(0),
                                  builder_.getInt64(sizeOf(inst.type)), alignOf(inst.type));
            return;
        case Op::SizeOf:
            // The one place a size becomes concrete: the target's data layout.
            values_[inst.result] =
                llvm::ConstantInt::get(llvmType(inst.type), sizeOf(inst.auxType),
                                       /*IsSigned=*/false);
            return;
        case Op::CallDirect: {
            llvm::Function* callee = functions_[inst.symbol];
            emitCall(inst, callee->getFunctionType(), callee, /*argStart=*/0,
                     inst.symbol->type);
            return;
        }
        case Op::CallIndirect: {
            mir::TypeRef fnType = calleeTypeOf(inst);
            emitCall(inst, llvmFnType(fnType), arg(inst, 0), /*argStart=*/1, fnType);
            return;
        }
        case Op::Br:
            builder_.CreateBr(blocks_[inst.target0]);
            return;
        case Op::CondBr:
            builder_.CreateCondBr(arg(inst, 0), blocks_[inst.target0], blocks_[inst.target1]);
            return;
        case Op::Ret:
            if (isAggregate(returnType_)) {
                // The MIR value is a pointer to the result; copy into the
                // caller-provided sret storage and return void.
                builder_.CreateMemCpy(sretArg_, alignOf(returnType_), arg(inst, 0),
                                      alignOf(returnType_),
                                      builder_.getInt64(sizeOf(returnType_)));
                builder_.CreateRetVoid();
                return;
            }
            builder_.CreateRet(arg(inst, 0));
            return;
        case Op::RetVoid:
            builder_.CreateRetVoid();
            return;
        case Op::Unreachable:
            builder_.CreateUnreachable();
            return;
        }
    }

    llvm::Value* arg(const mir::Inst& inst, size_t index) { return value(inst.args[index]); }

    /// The sema Fn type behind an indirect call's callee operand.
    static mir::TypeRef calleeTypeOf(const mir::Inst& inst) { return inst.auxType; }

    /// Shared call emission: threads the hidden sret slot through when the
    /// callee returns an aggregate. `argStart` skips the callee operand of
    /// indirect calls.
    void emitCall(const mir::Inst& inst, llvm::FunctionType* type, llvm::Value* callee,
                  size_t argStart, mir::TypeRef fnType) {
        bool sretCall = isAggregate(fnType->fnReturn);
        std::vector<llvm::Value*> args;
        llvm::Value* resultSlot = nullptr;
        if (sretCall) {
            resultSlot = entryAlloca(llvmType(fnType->fnReturn), "ret.tmp");
            args.push_back(resultSlot);
        }
        for (size_t i = argStart; i < inst.args.size(); ++i)
            args.push_back(arg(inst, i));
        llvm::CallInst* call = builder_.CreateCall(type, callee, args);
        call->setCallingConv(llvm::CallingConv::C);
        if (inst.result)
            values_[inst.result] = sretCall ? resultSlot : static_cast<llvm::Value*>(call);
    }

    llvm::Value* emitCast(const mir::Inst& inst) {
        llvm::Value* input = arg(inst, 0);
        llvm::Type* target = llvmType(inst.type);
        switch (inst.castKind) {
        case CastKind::Same:
            return input;
        case CastKind::IntCast:
            // Widths only become known here (usize/isize), so the trunc/ext
            // choice is the backend's; extension follows the SOURCE signedness.
            return builder_.CreateIntCast(input, target, sema::isSignedInteger(inst.auxType));
        case CastKind::BoolExt:
            return builder_.CreateZExt(input, target);
        case CastKind::FPExt:
            return builder_.CreateFPExt(input, target);
        case CastKind::FPTrunc:
            return builder_.CreateFPTrunc(input, target);
        case CastKind::SIToFP:
            return builder_.CreateSIToFP(input, target);
        case CastKind::UIToFP:
            return builder_.CreateUIToFP(input, target);
        case CastKind::FPToSI:
            return builder_.CreateFPToSI(input, target);
        case CastKind::FPToUI:
            return builder_.CreateFPToUI(input, target);
        case CastKind::PtrToInt:
            return builder_.CreatePtrToInt(input, target);
        case CastKind::IntToPtr:
            return builder_.CreateIntToPtr(input, target);
        case CastKind::PtrCast:
            return input; // opaque pointers: all pointer types are one type
        }
        return input;
    }

    static llvm::CmpInst::Predicate intPredicate(CmpPred pred) {
        switch (pred) {
        case CmpPred::Eq: return llvm::CmpInst::ICMP_EQ;
        case CmpPred::Ne: return llvm::CmpInst::ICMP_NE;
        case CmpPred::Slt: return llvm::CmpInst::ICMP_SLT;
        case CmpPred::Sle: return llvm::CmpInst::ICMP_SLE;
        case CmpPred::Sgt: return llvm::CmpInst::ICMP_SGT;
        case CmpPred::Sge: return llvm::CmpInst::ICMP_SGE;
        case CmpPred::Ult: return llvm::CmpInst::ICMP_ULT;
        case CmpPred::Ule: return llvm::CmpInst::ICMP_ULE;
        case CmpPred::Ugt: return llvm::CmpInst::ICMP_UGT;
        case CmpPred::Uge: return llvm::CmpInst::ICMP_UGE;
        }
        return llvm::CmpInst::ICMP_EQ;
    }

    /// MIR reuses the signed predicate names for floats; they map to LLVM's
    /// ordered comparisons (NaN compares false, as in C).
    static llvm::CmpInst::Predicate floatPredicate(CmpPred pred) {
        switch (pred) {
        case CmpPred::Eq: return llvm::CmpInst::FCMP_OEQ;
        case CmpPred::Ne: return llvm::CmpInst::FCMP_UNE;
        case CmpPred::Slt:
        case CmpPred::Ult: return llvm::CmpInst::FCMP_OLT;
        case CmpPred::Sle:
        case CmpPred::Ule: return llvm::CmpInst::FCMP_OLE;
        case CmpPred::Sgt:
        case CmpPred::Ugt: return llvm::CmpInst::FCMP_OGT;
        case CmpPred::Sge:
        case CmpPred::Uge: return llvm::CmpInst::FCMP_OGE;
        }
        return llvm::CmpInst::FCMP_OEQ;
    }
};

class LLVMBackend final : public CodegenBackend {
public:
    LLVMBackend() {
        llvm::InitializeAllTargetInfos();
        llvm::InitializeAllTargets();
        llvm::InitializeAllTargetMCs();
        llvm::InitializeAllAsmPrinters();
        llvm::InitializeAllAsmParsers();
    }

    std::string name() const override { return std::string("LLVM ") + LLVM_VERSION_STRING; }

    std::string hostTriple() const override { return llvm::sys::getDefaultTargetTriple(); }

    std::vector<std::string> supportedTargets() const override {
        std::vector<std::string> targets;
        for (const llvm::Target& target : llvm::TargetRegistry::targets())
            targets.push_back(std::string(target.getName()) + " - " +
                              std::string(target.getShortDescription()));
        std::sort(targets.begin(), targets.end());
        return targets;
    }

    bool emit(const mir::Module& module, const TargetOptions& options, EmitKind kind,
              const std::filesystem::path& outputPath, std::string& error) override {
        llvm::LLVMContext context;

        std::string tripleText =
            options.targetTriple.empty() ? hostTriple() : options.targetTriple;
        llvm::Triple triple(tripleText);

        std::string lookupError;
        const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, lookupError);
        if (!target) {
            error = "unsupported target '" + tripleText + "': " + lookupError;
            return false;
        }

        llvm::TargetOptions targetOptions;
        std::unique_ptr<llvm::TargetMachine> machine(target->createTargetMachine(
            triple, /*CPU=*/"generic", /*Features=*/"", targetOptions, llvm::Reloc::PIC_,
            std::nullopt, codeGenOptLevel(options.optLevel)));
        if (!machine) {
            error = "could not create a target machine for '" + tripleText + "'";
            return false;
        }

        std::unique_ptr<llvm::Module> llvmModule =
            buildIR(module, context,
                    {machine->createDataLayout(), triple, options.debugSources,
                     options.optLevel > 0},
                    error);
        if (!llvmModule)
            return false;

        runOptimizationPipeline(*llvmModule, *machine, options.optLevel);

        std::error_code ec;
        llvm::raw_fd_ostream out(outputPath.string(), ec,
                                 kind == EmitKind::IR ? llvm::sys::fs::OF_Text
                                                      : llvm::sys::fs::OF_None);
        if (ec) {
            error = "could not open '" + outputPath.string() + "': " + ec.message();
            return false;
        }

        if (kind == EmitKind::IR) {
            llvmModule->print(out, nullptr);
            out.flush();
            return !out.has_error();
        }

        llvm::legacy::PassManager codegenPasses;
        llvm::CodeGenFileType fileType = kind == EmitKind::Assembly
                                             ? llvm::CodeGenFileType::AssemblyFile
                                             : llvm::CodeGenFileType::ObjectFile;
        if (machine->addPassesToEmitFile(codegenPasses, out, nullptr, fileType)) {
            error = "the target cannot emit this file type";
            return false;
        }
        codegenPasses.run(*llvmModule);
        out.flush();
        if (out.has_error()) {
            error = "failed writing '" + outputPath.string() + "'";
            return false;
        }
        return true;
    }

private:
    static llvm::CodeGenOptLevel codeGenOptLevel(int level) {
        switch (level) {
        case 0: return llvm::CodeGenOptLevel::None;
        case 1: return llvm::CodeGenOptLevel::Less;
        case 2: return llvm::CodeGenOptLevel::Default;
        default: return llvm::CodeGenOptLevel::Aggressive;
        }
    }

    static llvm::OptimizationLevel passOptLevel(int level) {
        switch (level) {
        case 0: return llvm::OptimizationLevel::O0;
        case 1: return llvm::OptimizationLevel::O1;
        case 2: return llvm::OptimizationLevel::O2;
        default: return llvm::OptimizationLevel::O3;
        }
    }

    /// New pass manager (the current idiomatic API in LLVM 22). At -O0 the
    /// pipeline still runs mem2reg-equivalent cleanups via the O0 pipeline,
    /// which is what turns our slot-heavy MIR into registers.
    static void runOptimizationPipeline(llvm::Module& module, llvm::TargetMachine& machine,
                                        int optLevel) {
        llvm::LoopAnalysisManager loopAM;
        llvm::FunctionAnalysisManager functionAM;
        llvm::CGSCCAnalysisManager cgsccAM;
        llvm::ModuleAnalysisManager moduleAM;

        llvm::PassBuilder passBuilder(&machine);
        passBuilder.registerModuleAnalyses(moduleAM);
        passBuilder.registerCGSCCAnalyses(cgsccAM);
        passBuilder.registerFunctionAnalyses(functionAM);
        passBuilder.registerLoopAnalyses(loopAM);
        passBuilder.crossRegisterProxies(loopAM, functionAM, cgsccAM, moduleAM);

        llvm::ModulePassManager passes =
            optLevel == 0
                ? passBuilder.buildO0DefaultPipeline(llvm::OptimizationLevel::O0)
                : passBuilder.buildPerModuleDefaultPipeline(passOptLevel(optLevel));
        passes.run(module, moduleAM);
    }
};

} // namespace

std::unique_ptr<llvm::Module> buildIR(const mir::Module& module, llvm::LLVMContext& context,
                                      const IRTarget& target, std::string& error) {
    ModuleEmitter emitter(module, context, target);
    if (!emitter.build(error))
        return nullptr;
    return emitter.release();
}

std::unique_ptr<CodegenBackend> createLLVMBackend() { return std::make_unique<LLVMBackend>(); }

std::string llvmVersion() { return LLVM_VERSION_STRING; }

std::string hostTargetTriple() { return llvm::sys::getDefaultTargetTriple(); }

} // namespace anvil::backend
