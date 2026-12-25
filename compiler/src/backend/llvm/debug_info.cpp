#include "debug_info.hpp"

#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/TargetParser/Triple.h>

#include <algorithm>
#include <filesystem>

namespace anvil::backend {

DebugInfo::DebugInfo(llvm::Module& module, const SourceManager& sources, Span root, bool optimized,
                     TypeTranslator llvmType)
    : module_(module), di_(module), sources_(sources), llvmType_(std::move(llvmType)) {
    if (module.getTargetTriple().isWindowsMSVCEnvironment()) {
        module.addModuleFlag(llvm::Module::Warning, "CodeView", 1);
    } else {
        // Version 4 is the newest that every debugger still in use reads.
        module.addModuleFlag(llvm::Module::Warning, "Dwarf Version", 4);
    }
    module.addModuleFlag(llvm::Module::Warning, "Debug Info Version", llvm::DEBUG_METADATA_VERSION);
    // Debuggers do not know Anvil. Calling it C gives the right printing and expressions:
    // the types, calling convention and most operators are C's.
    unit_ = di_.createCompileUnit(llvm::DISourceLanguageName(llvm::dwarf::DW_LANG_C99),
                                  file(root.file), "anvilc", optimized, "", 0);
}

uint64_t DebugInfo::sizeInBits(llvm::Type* type) const {
    return module_.getDataLayout().getTypeAllocSizeInBits(type).getFixedValue();
}

llvm::DIFile* DebugInfo::file(FileID id) {
    llvm::DIFile*& entry = files_[id.value];
    if (!entry) {
        std::error_code ec;
        std::filesystem::path path(std::string(sources_.fileName(id)));
        std::filesystem::path full = std::filesystem::weakly_canonical(path, ec);
        if (ec)
            full = path;
        entry = di_.createFile(full.filename().string(), full.parent_path().string());
    }
    return entry;
}

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

llvm::DIType* DebugInfo::type(mir::TypeRef type) {
    auto found = types_.find(type);
    if (found != types_.end())
        return found->second;
    llvm::DIType* translated = translate(type);
    types_[type] = translated;
    return translated;
}

llvm::DIType* DebugInfo::translate(mir::TypeRef type) {
    using K = sema::Type::Kind;
    using P = sema::PrimKind;
    switch (type->kind) {
    case K::Prim: {
        unsigned encoding = type->prim == P::Bool         ? llvm::dwarf::DW_ATE_boolean
                            : sema::isFloat(type)         ? llvm::dwarf::DW_ATE_float
                            : sema::isSignedInteger(type) ? llvm::dwarf::DW_ATE_signed
                            // Shown as a character too, which makes text readable.
                            : type->prim == P::U8 ? llvm::dwarf::DW_ATE_unsigned_char
                                                  : llvm::dwarf::DW_ATE_unsigned;
        return di_.createBasicType(sema::typeToString(type), sizeInBits(llvmType_(type)), encoding);
    }
    case K::Pointer: {
        uint64_t size = module_.getDataLayout().getPointerSizeInBits();
        return di_.createPointerType(this->type(type->element), size);
    }
    case K::Fn:
        return di_.createPointerType(signature(type),
                                     module_.getDataLayout().getPointerSizeInBits());
    case K::Array: {
        llvm::Type* layout = llvmType_(type);
        llvm::Metadata* range = di_.getOrCreateSubrange(0, int64_t(type->arraySize));
        return di_.createArrayType(
            sizeInBits(layout),
            uint32_t(module_.getDataLayout().getABITypeAlign(layout).value() * 8),
            this->type(type->element), di_.getOrCreateArray(range));
    }
    case K::Struct: {
        auto* layout = llvm::cast<llvm::StructType>(llvmType_(type));
        Span declaration = type->structDecl ? type->structDecl->nameSpan : Span{};
        // A struct can point to itself, so its name has to exist before its members do.
        llvm::DICompositeType* forward = di_.createReplaceableCompositeType(
            llvm::dwarf::DW_TAG_structure_type, type->name, unit_, nullptr, 0);
        types_[type] = forward;
        llvm::DICompositeType* full = structure(type->name, declaration, type->fields, layout);
        forward->replaceAllUsesWith(full);
        llvm::MDNode::deleteTemporary(forward);
        return full;
    }
    case K::Choice: {
        llvm::DICompositeType* forward = di_.createReplaceableCompositeType(
            llvm::dwarf::DW_TAG_structure_type, type->name, unit_, nullptr, 0);
        types_[type] = forward;
        llvm::DICompositeType* full = choice(type);
        forward->replaceAllUsesWith(full);
        llvm::MDNode::deleteTemporary(forward);
        return full;
    }
    case K::Slice: {
        auto* layout = llvm::cast<llvm::StructType>(llvmType_(type));
        const llvm::StructLayout* offsets = module_.getDataLayout().getStructLayout(layout);
        uint64_t word = module_.getDataLayout().getPointerSizeInBits();
        llvm::DIType* pointer = di_.createPointerType(this->type(type->element), word);
        llvm::DIType* length = di_.createBasicType("usize", word, llvm::dwarf::DW_ATE_unsigned);
        bool isStr = type->element->kind == K::Prim && type->element->prim == P::U8;
        return di_.createStructType(
            unit_, isStr ? "str" : sema::typeToString(type), nullptr, 0, sizeInBits(layout), 0,
            llvm::DINode::FlagZero, nullptr,
            di_.getOrCreateArray(
                {member("ptr", {}, pointer, word, offsets->getElementOffsetInBits(0)),
                 member("len", {}, length, word, offsets->getElementOffsetInBits(1))}));
    }
    default:
        return nullptr; // void
    }
}

llvm::DIDerivedType* DebugInfo::member(const std::string& name, Span declaration,
                                       llvm::DIType* type, uint64_t size, uint64_t offset) {
    bool known = declaration.isValid();
    return di_.createMemberType(unit_, name, known ? file(declaration.file) : nullptr,
                                known ? sources_.lineCol(declaration.file, declaration.begin).line
                                      : 0,
                                size, 0, offset, llvm::DINode::FlagZero, type);
}

llvm::DICompositeType* DebugInfo::structure(const std::string& name, Span declaration,
                                            const std::vector<sema::Type::Field>& fields,
                                            llvm::StructType* layout) {
    const llvm::StructLayout* offsets = module_.getDataLayout().getStructLayout(layout);
    std::vector<llvm::Metadata*> members;
    for (unsigned i = 0; i < fields.size(); ++i)
        members.push_back(member(fields[i].name, fields[i].span, type(fields[i].type),
                                 sizeInBits(layout->getElementType(i)),
                                 offsets->getElementOffsetInBits(i)));
    bool known = declaration.isValid();
    return di_.createStructType(
        unit_, name, known ? file(declaration.file) : nullptr,
        known ? sources_.lineCol(declaration.file, declaration.begin).line : 0, sizeInBits(layout),
        0, llvm::DINode::FlagZero, nullptr, di_.getOrCreateArray(members));
}

/// A choice shows as { case = Circle, as = { Circle = { radius = 2 }, ... } }.
llvm::DICompositeType* DebugInfo::choice(mir::TypeRef type) {
    auto* layout = llvm::cast<llvm::StructType>(llvmType_(type));
    const llvm::StructLayout* offsets = module_.getDataLayout().getStructLayout(layout);
    Span declaration = type->choiceDecl ? type->choiceDecl->nameSpan : Span{};
    llvm::DIFile* where = declaration.isValid() ? file(declaration.file) : nullptr;

    std::vector<llvm::Metadata*> names;
    std::vector<llvm::Metadata*> payloads;
    for (size_t i = 0; i < type->cases.size(); ++i) {
        const sema::Type::Case& c = type->cases[i];
        names.push_back(di_.createEnumerator(c.name, uint64_t(i), /*IsUnsigned=*/true));
        if (!c.payloadStruct)
            continue;
        auto* payload = llvm::cast<llvm::StructType>(llvmType_(c.payloadStruct));
        payloads.push_back(member(c.name, c.span,
                                  structure(type->name + "." + c.name, c.span, c.fields, payload),
                                  sizeInBits(payload), 0));
    }
    llvm::DIType* tag = di_.createEnumerationType(unit_, type->name + ".case", where, 0, 32, 32,
                                                  di_.getOrCreateArray(names), nullptr);
    std::vector<llvm::Metadata*> members{member("case", {}, tag, 32, 0)};
    if (!payloads.empty()) {
        uint64_t size = sizeInBits(layout->getElementType(1));
        llvm::DIType* any =
            di_.createUnionType(unit_, type->name + ".as", where, 0, size, 0,
                                llvm::DINode::FlagZero, di_.getOrCreateArray(payloads));
        members.push_back(member("as", {}, any, size, offsets->getElementOffsetInBits(1)));
    }
    return di_.createStructType(
        unit_, type->name, where,
        where ? sources_.lineCol(declaration.file, declaration.begin).line : 0, sizeInBits(layout),
        0, llvm::DINode::FlagZero, nullptr, di_.getOrCreateArray(members));
}

llvm::DISubroutineType* DebugInfo::signature(mir::TypeRef type) {
    std::vector<llvm::Metadata*> parts{this->type(type->fnReturn)};
    for (mir::TypeRef param : type->fnParams)
        parts.push_back(this->type(param));
    return di_.createSubroutineType(di_.getOrCreateTypeArray(parts));
}

// ---------------------------------------------------------------------------
// Globals, functions, variables
// ---------------------------------------------------------------------------

void DebugInfo::global(const mir::GlobalVar& g, llvm::GlobalVariable* variable) {
    Span span = g.symbol->span;
    if (!span.isValid())
        return;
    // With a linkage name, gdb would only know the variable by that.
    variable->addDebugInfo(di_.createGlobalVariableExpression(
        unit_, g.symbol->name, /*LinkageName=*/"", file(span.file),
        sources_.lineCol(span.file, span.begin).line, type(g.type), /*IsLocalToUnit=*/false));
}

void DebugInfo::beginFunction(const mir::Function& fn, llvm::Function* function,
                              llvm::IRBuilder<>& builder) {
    Span span = fn.symbol->span;
    scopes_.clear();
    unsigned line = sources_.lineCol(span.file, span.begin).line;
    function_ = di_.createFunction(file(span.file), fn.symbol->name, fn.name, file(span.file), line,
                                   signature(fn.type), line, llvm::DINode::FlagPrototyped,
                                   llvm::DISubprogram::SPFlagDefinition);
    function->setSubprogram(function_);
    function->addFnAttr("frame-pointer", "all");

    // One lexical block for each source block that declares something.
    std::vector<Span> blocks;
    for (const mir::Slot& slot : fn.slots)
        if (slot.span.isValid() && slot.scope.isValid() &&
            // Not std::find, which MSVC's library fails to compile for a Span.
            std::none_of(blocks.begin(), blocks.end(),
                         [&](const Span& block) { return block == slot.scope; }))
            blocks.push_back(slot.scope);
    std::sort(blocks.begin(), blocks.end(), [](const Span& a, const Span& b) {
        return a.begin != b.begin ? a.begin < b.begin : a.end > b.end;
    });
    for (const Span& block : blocks) {
        LineCol start = sources_.lineCol(block.file, block.begin);
        llvm::DIScope* scope =
            &block == &blocks[0] && fn.numParams > 0
                ? static_cast<llvm::DIScope*>(function_)
                : di_.createLexicalBlock(scopeAt(block), file(block.file), start.line, start.col);
        scopes_.push_back({block, scope});
    }
    builder.SetCurrentDebugLocation(llvm::DebugLoc());
}

llvm::DIScope* DebugInfo::scopeAt(Span span) {
    // Blocks nest, so the last one that covers the position is the innermost.
    for (size_t i = scopes_.size(); i-- > 0;)
        if (scopes_[i].span.begin <= span.begin && span.begin < scopes_[i].span.end)
            return scopes_[i].scope;
    return function_;
}

void DebugInfo::variable(const mir::Function& fn, uint32_t slot, llvm::Value* storage,
                         bool indirect, llvm::IRBuilder<>& builder) {
    const mir::Slot& info = fn.slots[slot];
    if (!info.span.isValid())
        return; // a temporary of the compiler's
    LineCol start = sources_.lineCol(info.span.file, info.span.begin);
    llvm::DIFile* where = file(info.span.file);
    llvm::DIScope* scope = function_;
    llvm::DILocalVariable* described = nullptr;
    if (slot < fn.numParams) {
        described = di_.createParameterVariable(function_, info.name, slot + 1, where, start.line,
                                                type(info.type), /*AlwaysPreserve=*/true);
    } else {
        for (const Scope& s : scopes_)
            if (s.span == info.scope)
                scope = s.scope;
        described = di_.createAutoVariable(scope, info.name, where, start.line, type(info.type),
                                           /*AlwaysPreserve=*/true);
    }
    llvm::SmallVector<uint64_t, 1> expression;
    if (indirect)
        expression.push_back(llvm::dwarf::DW_OP_deref);
    di_.insertDeclare(storage, described, di_.createExpression(expression),
                      llvm::DILocation::get(module_.getContext(), start.line, start.col, scope),
                      builder.GetInsertBlock());
}

void DebugInfo::at(Span span, llvm::IRBuilder<>& builder) {
    if (!span.isValid()) {
        // Line 0 means "no particular line", which calls are required to say.
        builder.SetCurrentDebugLocation(
            llvm::DILocation::get(module_.getContext(), 0, 0, function_));
        return;
    }
    LineCol start = sources_.lineCol(span.file, span.begin);
    builder.SetCurrentDebugLocation(
        llvm::DILocation::get(module_.getContext(), start.line, start.col, scopeAt(span)));
}

} // namespace anvil::backend
