#include "anvil/mir/parse.hpp"

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <unordered_map>

namespace anvil::mir {

namespace {

/// A cursor over one line of MIR text, with the file offset of each token so
/// diagnostics can point at it.
class Cursor {
public:
    Cursor(std::string_view line, FileID file, uint32_t lineStart)
        : line_(line), file_(file), lineStart_(lineStart) {}

    bool done() const { return pos_ >= line_.size(); }
    char peek() const { return pos_ < line_.size() ? line_[pos_] : '\0'; }
    std::string_view rest() const { return line_.substr(pos_); }

    Span here(size_t length = 1) const {
        auto begin = static_cast<uint32_t>(lineStart_ + pos_);
        return {file_, begin, begin + static_cast<uint32_t>(length)};
    }

    void skipSpaces() {
        while (pos_ < line_.size() && line_[pos_] == ' ')
            ++pos_;
    }

    /// Consumes `word` if it is next. Does not require a following boundary:
    /// the grammar is dotted ("cast.int.i64"), so callers match piecewise.
    bool eat(std::string_view word) {
        if (line_.compare(pos_, word.size(), word) != 0)
            return false;
        pos_ += word.size();
        return true;
    }

    /// A cursor over the next `length` bytes, keeping file offsets, so a
    /// sub-grammar can be parsed without the rest of the line in view.
    Cursor slice(size_t length) const {
        return Cursor(line_.substr(pos_, length), file_,
                      static_cast<uint32_t>(lineStart_ + pos_));
    }

    void advance(size_t count) { pos_ = std::min(line_.size(), pos_ + count); }

    /// Everything up to (not including) any of `stops`.
    std::string_view until(std::string_view stops) {
        size_t begin = pos_;
        while (pos_ < line_.size() && stops.find(line_[pos_]) == std::string_view::npos)
            ++pos_;
        return line_.substr(begin, pos_ - begin);
    }

    std::optional<uint64_t> number() {
        size_t begin = pos_;
        if (pos_ < line_.size() && (line_[pos_] == '-' || line_[pos_] == '+'))
            ++pos_;
        while (pos_ < line_.size() && line_[pos_] >= '0' && line_[pos_] <= '9')
            ++pos_;
        if (pos_ == begin)
            return std::nullopt;
        std::string digits(line_.substr(begin, pos_ - begin));
        // Values are printed from a uint64_t, so they can exceed int64 range;
        // a leading '-' only appears in float literals.
        return digits[0] == '-' ? static_cast<uint64_t>(std::strtoll(digits.c_str(), nullptr, 10))
                                : std::strtoull(digits.c_str(), nullptr, 10);
    }

private:
    std::string_view line_;
    FileID file_;
    uint32_t lineStart_;
    size_t pos_ = 0;
};

const std::unordered_map<std::string_view, sema::PrimKind>& primNames() {
    static const std::unordered_map<std::string_view, sema::PrimKind> names{
        {"i8", sema::PrimKind::I8},       {"i16", sema::PrimKind::I16},
        {"i32", sema::PrimKind::I32},     {"i64", sema::PrimKind::I64},
        {"u8", sema::PrimKind::U8},       {"u16", sema::PrimKind::U16},
        {"u32", sema::PrimKind::U32},     {"u64", sema::PrimKind::U64},
        {"f32", sema::PrimKind::F32},     {"f64", sema::PrimKind::F64},
        {"bool", sema::PrimKind::Bool},   {"usize", sema::PrimKind::Usize},
        {"isize", sema::PrimKind::Isize},
    };
    return names;
}

struct OpSpelling {
    std::string_view text;
    Op op;
};

/// Arithmetic and bitwise ops, longest first where one name prefixes another.
const std::vector<OpSpelling>& typedOps() {
    static const std::vector<OpSpelling> ops{
        {"iadd", Op::IAdd}, {"isub", Op::ISub}, {"imul", Op::IMul}, {"sdiv", Op::SDiv},
        {"udiv", Op::UDiv}, {"srem", Op::SRem}, {"urem", Op::URem}, {"fadd", Op::FAdd},
        {"fsub", Op::FSub}, {"fmul", Op::FMul}, {"fdiv", Op::FDiv}, {"fneg", Op::FNeg},
        {"and", Op::And},   {"or", Op::Or},     {"xor", Op::Xor},   {"shl", Op::Shl},
        {"lshr", Op::LShr}, {"ashr", Op::AShr},
    };
    return ops;
}

const std::vector<std::pair<std::string_view, CmpPred>>& predNames() {
    static const std::vector<std::pair<std::string_view, CmpPred>> preds{
        {"eq", CmpPred::Eq},   {"ne", CmpPred::Ne},   {"slt", CmpPred::Slt},
        {"sle", CmpPred::Sle}, {"sgt", CmpPred::Sgt}, {"sge", CmpPred::Sge},
        {"ult", CmpPred::Ult}, {"ule", CmpPred::Ule}, {"ugt", CmpPred::Ugt},
        {"uge", CmpPred::Uge},
    };
    return preds;
}

/// Longest first: "fptosi" must not be matched as "fptrunc"'s prefix, and
/// "ptrtoint" must not be shadowed by "ptrcast".
const std::vector<std::pair<std::string_view, CastKind>>& castNames() {
    static const std::vector<std::pair<std::string_view, CastKind>> casts{
        {"same", CastKind::Same},         {"inttoptr", CastKind::IntToPtr},
        {"int", CastKind::IntCast},       {"boolext", CastKind::BoolExt},
        {"fpext", CastKind::FPExt},       {"fptrunc", CastKind::FPTrunc},
        {"sitofp", CastKind::SIToFP},     {"uitofp", CastKind::UIToFP},
        {"fptosi", CastKind::FPToSI},     {"fptoui", CastKind::FPToUI},
        {"ptrtoint", CastKind::PtrToInt}, {"ptrcast", CastKind::PtrCast},
    };
    return casts;
}

} // namespace

/// The reader proper.
///
/// Two passes over the text: the first creates every named type and symbol so
/// forward references resolve, the second fills them in and builds the
/// functions. A `type` declaration may name a type declared later (the printer
/// records a struct before walking its fields, so pointer cycles terminate),
/// and an instruction may call a function declared further down.
class Parser {
public:
    Parser(FileID file, SourceManager& sources, ParsedModule& out, DiagnosticEngine& diags)
        : file_(file), sources_(sources), text_(sources.contents(file)), out_(out), diags_(diags) {}

    bool run() {
        splitLines();
        // Three passes, each needing the previous one complete:
        //   1. create named types (empty) and symbols, so forward references
        //      resolve at all -- a type declaration may name a type declared
        //      later, since the printer records a struct before walking its
        //      fields so pointer cycles terminate;
        //   2. fill type layouts and signatures, so a call reaching a function
        //      defined further down knows its return type;
        //   3. build function bodies.
        declarePass();
        if (diags_.hadError())
            return false;
        signaturePass();
        if (diags_.hadError())
            return false;
        bodyPass();
        return !diags_.hadError();
    }

private:
    struct Line {
        std::string_view text;
        uint32_t start;
    };

    void splitLines() {
        size_t begin = 0;
        while (begin <= text_.size()) {
            size_t end = text_.find('\n', begin);
            if (end == std::string_view::npos)
                end = text_.size();
            std::string_view one = text_.substr(begin, end - begin);
            if (!one.empty() && one.back() == '\r')
                one.remove_suffix(1);
            lines_.push_back({one, static_cast<uint32_t>(begin)});
            if (end == text_.size())
                break;
            begin = end + 1;
        }
    }

    Cursor cursorFor(const Line& line) const { return Cursor(line.text, file_, line.start); }

    void error(Span span, std::string message) {
        diags_.error(DiagCode::InvalidMir, span, std::move(message));
    }

    // --- pass 1: create named types and symbols -------------------------

    void declarePass() {
        for (const Line& line : lines_) {
            Cursor cur = cursorFor(line);
            if (cur.eat("type @")) {
                std::string name(cur.until(" "));
                if (!cur.eat(" = ")) {
                    error(cur.here(), "expected ' = ' in a type declaration");
                    continue;
                }
                if (named_.count(name) != 0) {
                    error(cur.here(), "duplicate type declaration '" + name + "'");
                    continue;
                }
                // Created empty; the second pass fills fields and cases, so a
                // declaration naming a later type still resolves. "Name'2" is
                // the second type that was declared as Name.
                std::string declared = name.substr(0, name.find('\''));
                named_[name] = cur.eat("choice")
                                   ? out_.types.declareChoice(nullptr, declared)
                                   : out_.types.anonymousStruct(declared);
                continue;
            }
            if (cur.eat("global @")) {
                declareSymbol(std::string(cur.until(":")), sema::Symbol::Kind::Var);
                continue;
            }
            bool isExtern = cur.eat("extern ");
            if (cur.eat("fn @"))
                declareSymbol(std::string(cur.until("(")), sema::Symbol::Kind::Fn, isExtern);
        }
    }

    void declareSymbol(std::string name, sema::Symbol::Kind kind, bool isExtern = false) {
        if (symbols_.count(name) != 0)
            return; // a function may be both declared and defined
        sema::Symbol& symbol = out_.symbols.emplace_back();
        symbol.kind = kind;
        // A declared name has no dots, so the module's name ends at the last one.
        symbol.name = name.substr(name.rfind('.') + 1);
        symbol.linkName = name;
        symbol.isGlobal = true;
        (void)isExtern;
        symbols_[name] = &symbol;
    }

    // --- positions (see print.hpp) --------------------------------------

    /// Splits off what stands behind the " !" of a line; nothing where there is none.
    static std::optional<Cursor> takePosition(Cursor& line) {
        size_t at = line.rest().rfind(" !");
        if (at == std::string_view::npos)
            return std::nullopt;
        Cursor position = line;
        position.advance(at + 2);
        line = line.slice(at);
        return position;
    }

    void readFile(Cursor& cur) {
        std::optional<uint64_t> index = cur.number();
        if (!index || *index != out_.module.files.size() + 1 || !cur.eat(" \"")) {
            error(cur.here(), "expected the next file's number and path");
            return;
        }
        std::string path;
        if (!readString(cur, path))
            return;
        std::string blank;
        cur.eat("\"");
        while (cur.eat(" ")) {
            std::optional<uint64_t> length = cur.number();
            // Every line but the last includes its line break.
            if (!length || blank.size() + *length > UINT32_MAX || (!cur.done() && *length == 0)) {
                error(cur.here(), "expected the length of a line");
                return;
            }
            blank.append(*length, ' ');
            if (!cur.done())
                blank.back() = '\n';
        }
        if (!cur.done()) {
            error(cur.here(), "unexpected text after a file's lines");
            return;
        }
        out_.module.files.push_back(sources_.addFile(std::move(path), std::move(blank)));
    }

    std::optional<uint32_t> offset(Cursor& cur, FileID file) {
        Span at = cur.here();
        std::optional<uint64_t> value = cur.number();
        if (value && file.isValid() && *value <= sources_.contents(file).size())
            return static_cast<uint32_t>(*value);
        error(at, "expected a position in the source file");
        return std::nullopt;
    }

    /// "f2:130"
    Span location(Cursor& cur) {
        std::optional<uint64_t> index = cur.eat("f") ? cur.number() : std::nullopt;
        if (!index || *index == 0 || *index > out_.module.files.size() || !cur.eat(":")) {
            error(cur.here(), "expected 'f<file>:<offset>'");
            return {};
        }
        FileID file = out_.module.files[*index - 1];
        std::optional<uint32_t> begin = offset(cur, file);
        return begin ? Span{file, *begin, *begin} : Span{};
    }

    void expectEnd(const Cursor& position) {
        if (!position.done())
            error(position.here(), "unexpected text after a position");
    }

    /// " <name>:<offset>", for a field or a case.
    void namedLocation(Cursor& cur, FileID file, std::string& name, Span& span) {
        if (!cur.eat(" ")) {
            error(cur.here(), "expected the name and position of every member");
            return;
        }
        std::string read(cur.until(":"));
        cur.eat(":");
        if (std::optional<uint32_t> begin = offset(cur, file)) {
            name = std::move(read);
            span = {file, *begin, *begin};
        }
    }

    void positionType(Cursor& cur, sema::Type& type) {
        type.span = location(cur);
        for (sema::Type::Field& field : type.fields)
            namedLocation(cur, type.span.file, field.name, field.span);
        for (sema::Type::Case& c : type.cases) {
            namedLocation(cur, type.span.file, c.name, c.span);
            for (sema::Type::Field& field : c.fields)
                namedLocation(cur, type.span.file, field.name, field.span);
            // Debug info describes payloads that no instruction uses too.
            if (!c.payloadStruct && !c.fields.empty()) {
                sema::Type* payload = out_.types.anonymousStruct(type.name + "." + c.name);
                payload->fields = c.fields;
                c.payloadStruct = payload;
            }
        }
    }

    // --- types ----------------------------------------------------------

    /// Parses a type from the cursor. Stops at the first character that cannot
    /// continue a type, so callers can parse `i32, i64` or `i32)` without
    /// pre-splitting.
    TypeRef type(Cursor& cur) {
        if (cur.eat("^")) {
            TypeRef pointee = type(cur);
            return pointee ? out_.types.pointerTo(pointee) : nullptr;
        }
        if (cur.eat("[]")) {
            TypeRef element = type(cur);
            return element ? out_.types.sliceOf(element) : nullptr;
        }
        if (cur.eat("[")) {
            std::optional<uint64_t> size = cur.number();
            if (!size || !cur.eat("]")) {
                error(cur.here(), "expected '[<count>]' in an array type");
                return nullptr;
            }
            TypeRef element = type(cur);
            return element ? out_.types.arrayOf(element, *size) : nullptr;
        }
        if (cur.eat("fn(")) {
            std::vector<TypeRef> params;
            if (!cur.eat(")")) {
                while (true) {
                    TypeRef param = type(cur);
                    if (!param)
                        return nullptr;
                    params.push_back(param);
                    if (cur.eat(", "))
                        continue;
                    if (cur.eat(")"))
                        break;
                    error(cur.here(), "expected ',' or ')' in a function type");
                    return nullptr;
                }
            }
            TypeRef returnType = out_.types.voidType();
            if (cur.eat(" -> ")) {
                returnType = type(cur);
                if (!returnType)
                    return nullptr;
            }
            return out_.types.fnType(std::move(params), returnType);
        }

        // A primitive, `void`, or a nominal name. Nominal names may contain
        // dots ("Shape.Circle"), so read greedily and match the longest
        // declared name; a trailing ".<index>" belongs to `fieldaddr`.
        Span at = cur.here();
        std::string word(cur.until(" ,)]}-"));
        if (word == "void")
            return out_.types.voidType();
        if (auto found = primNames().find(word); found != primNames().end())
            return out_.types.prim(found->second);
        if (auto found = named_.find(word); found != named_.end())
            return found->second;
        error({at.file, at.begin, at.begin + static_cast<uint32_t>(word.size())},
              "unknown type '" + word + "'");
        return nullptr;
    }

    // --- pass 2: fill everything in --------------------------------------

    void signaturePass() {
        for (size_t index = 0; index < lines_.size(); ++index) {
            const Line& line = lines_[index];
            if (line.text.empty())
                continue;
            Cursor cur = cursorFor(line);
            if (cur.eat("module ")) {
                out_.module.name = std::string(cur.rest());
                continue;
            }
            if (cur.eat("file f")) {
                readFile(cur);
                continue;
            }
            if (cur.eat("type @")) {
                std::optional<Cursor> position = takePosition(cur);
                sema::Type* type = fillTypeDecl(cur);
                if (type && position) {
                    positionType(*position, *type);
                    expectEnd(*position);
                }
                continue;
            }
            if (cur.eat("str s")) {
                fillString(cur);
                continue;
            }
            if (cur.eat("global @")) {
                fillGlobal(cur);
                continue;
            }
            bool isExtern = cur.eat("extern ");
            if (cur.eat("fn @")) {
                readSignature(cur, index, isExtern);
                continue;
            }
            // Slots, blocks and instructions belong to the function whose
            // header was just read; this pass skips them.
            if (line.text == "}" || cur.eat("  ") || cur.eat("b"))
                continue;
            error(cur.here(), "unexpected line in MIR text");
            return;
        }
    }

    void bodyPass() {
        for (const auto& [headerLine, functionIndex] : bodies_) {
            fillBody(headerLine, out_.module.functions[functionIndex]);
            if (diags_.hadError())
                return;
        }
    }

    /// Null after an error.
    sema::Type* fillTypeDecl(Cursor& cur) {
        std::string name(cur.until(" "));
        auto found = named_.find(name);
        if (found == named_.end()) {
            error(cur.here(), "undeclared type '" + name + "'");
            return nullptr;
        }
        sema::Type* target = found->second;
        cur.eat(" = ");
        if (cur.eat("struct {")) {
            if (cur.eat("}"))
                return target;
            cur.skipSpaces();
            while (true) {
                TypeRef field = type(cur);
                if (!field)
                    return nullptr;
                target->fields.push_back({/*name=*/"", Span{}, field});
                if (cur.eat(", "))
                    continue;
                break;
            }
            return target;
        }
        if (!cur.eat("choice {")) {
            error(cur.here(), "expected 'struct' or 'choice' in a type declaration");
            return nullptr;
        }
        if (cur.eat("}"))
            return target;
        cur.skipSpaces();
        while (true) {
            sema::Type::Case one;
            one.name = std::string(cur.until("("));
            if (!cur.eat("(")) {
                error(cur.here(), "expected '(' after a case name");
                return nullptr;
            }
            if (!cur.eat(")")) {
                while (true) {
                    TypeRef field = type(cur);
                    if (!field)
                        return nullptr;
                    one.fields.push_back({/*name=*/"", Span{}, field});
                    if (cur.eat(", "))
                        continue;
                    if (cur.eat(")"))
                        break;
                    error(cur.here(), "expected ',' or ')' in a case payload");
                    return nullptr;
                }
            }
            // "Shape'2" has the payload structs "Shape.Circle'2" and so on; one that no
            // instruction uses is not in the text.
            size_t mark = std::min(name.find('\''), name.size());
            auto payload = named_.find(name.substr(0, mark) + "." + one.name + name.substr(mark));
            if (payload != named_.end())
                one.payloadStruct = payload->second;
            target->cases.push_back(std::move(one));
            if (cur.eat(", "))
                continue;
            break;
        }
        return target;
    }

    void fillString(Cursor& cur) {
        cur.until("=");
        cur.eat("= \"");
        std::string value;
        if (readString(cur, value))
            out_.module.strings.push_back(std::move(value));
    }

    /// Reads up to the closing quote.
    bool readString(Cursor& cur, std::string& value) {
        while (!cur.done()) {
            char c = cur.peek();
            if (c == '"')
                break;
            if (!cur.eat("\\")) {
                value.push_back(c);
                cur.eat(std::string_view(&c, 1));
                continue;
            }
            if (cur.eat("n"))
                value.push_back('\n');
            else if (cur.eat("\\"))
                value.push_back('\\');
            else if (cur.eat("\""))
                value.push_back('"');
            else if (cur.eat("x")) {
                std::string hex(cur.rest().substr(0, 2));
                value.push_back(static_cast<char>(std::strtoul(hex.c_str(), nullptr, 16)));
                cur.eat(hex);
            } else {
                error(cur.here(), "unknown escape in a string literal");
                return false;
            }
        }
        return true;
    }

    void fillGlobal(Cursor& cur) {
        std::optional<Cursor> position = takePosition(cur);
        GlobalVar global;
        global.name = std::string(cur.until(":"));
        cur.eat(": ");
        global.type = type(cur);
        if (!global.type)
            return;
        if (!cur.eat(" = ")) {
            error(cur.here(), "expected ' = ' in a global declaration");
            return;
        }
        std::string value(cur.rest());
        // Floats print as fmtFloat writes them; anything not purely digits is one.
        if (value.find_first_not_of("0123456789") == std::string::npos) {
            global.initInt = std::strtoull(value.c_str(), nullptr, 10);
        } else {
            global.initIsFloat = true;
            global.initFloat = std::strtod(value.c_str(), nullptr);
        }
        sema::Symbol* symbol = lookup(cur, global.name, "global");
        if (!symbol)
            return;
        symbol->type = global.type;
        symbol->constIsFloat = global.initIsFloat;
        symbol->constInt = global.initInt;
        symbol->constFloat = global.initFloat;
        if (position) {
            symbol->span = location(*position);
            expectEnd(*position);
        }
        global.symbol = symbol;
        out_.module.globals.push_back(std::move(global));
    }

    void readSignature(Cursor& cur, size_t index, bool isExtern) {
        std::optional<Cursor> position = takePosition(cur);
        Function fn;
        fn.isExtern = isExtern;
        fn.name = std::string(cur.until("("));
        cur.eat("(");
        std::vector<TypeRef> params;
        if (!cur.eat(")")) {
            while (true) {
                TypeRef param = type(cur);
                if (!param)
                    return;
                params.push_back(param);
                if (cur.eat(", "))
                    continue;
                if (cur.eat(")"))
                    break;
                error(cur.here(), "expected ',' or ')' in a parameter list");
                return;
            }
        }
        TypeRef returnType = out_.types.voidType();
        if (cur.eat(" -> ")) {
            returnType = type(cur);
            if (!returnType)
                return;
        }
        fn.type = out_.types.fnType(std::move(params), returnType);
        sema::Symbol* symbol = lookup(cur, fn.name, "function");
        if (!symbol)
            return;
        symbol->type = fn.type;
        fn.symbol = symbol;
        if (position) {
            symbol->span = location(*position);
            expectEnd(*position);
        }

        if (!isExtern) {
            if (!cur.eat(" {")) {
                error(cur.here(), "expected '{' after a function signature");
                return;
            }
            bodies_.push_back({index, out_.module.functions.size()});
        }
        out_.module.functions.push_back(std::move(fn));
    }

    void fillBody(size_t index, Function& fn) {
        uint32_t maxValue = 0;
        while (++index < lines_.size()) {
            Cursor line = cursorFor(lines_[index]);
            std::optional<Cursor> position = takePosition(line);
            Cursor body = line;
            if (body.eat("}"))
                break;
            if (body.eat("  slot %")) {
                readSlot(body, position, fn);
                continue;
            }
            Cursor blockHeader = line;
            if (blockHeader.eat("b")) {
                std::optional<uint64_t> id = blockHeader.number();
                if (id && blockHeader.eat(":")) {
                    fn.blocks.push_back({static_cast<BlockId>(*id), {}});
                    continue;
                }
            }
            if (fn.blocks.empty()) {
                error(body.here(), "an instruction outside any block");
                return;
            }
            Cursor inst = line;
            std::optional<Inst> one = readInst(inst);
            if (!one)
                return;
            if (position) {
                FileID file = fn.symbol->span.file;
                std::optional<uint32_t> begin = offset(*position, file);
                if (!begin)
                    return;
                one->span = {file, *begin, *begin};
                expectEnd(*position);
            }
            maxValue = std::max(maxValue, one->result);
            for (ValueId arg : one->args)
                maxValue = std::max(maxValue, arg);
            fn.blocks.back().insts.push_back(std::move(*one));
        }
        fn.numValues = maxValue + 1;
    }

    void readSlot(Cursor& cur, std::optional<Cursor>& position, Function& fn) {
        cur.number(); // the index, implied by position
        if (!cur.eat(": ")) {
            error(cur.here(), "expected ': <type>' in a slot declaration");
            return;
        }
        Slot slot;
        slot.type = type(cur);
        if (!slot.type)
            return;
        if (cur.eat(" ; "))
            slot.name = std::string(cur.until("("));
        // Trailing space before "(param)" is part of the separator above.
        while (!slot.name.empty() && slot.name.back() == ' ')
            slot.name.pop_back();
        if (cur.eat("(param)"))
            fn.numParams = static_cast<uint32_t>(fn.slots.size()) + 1;
        if (position) {
            FileID file = fn.symbol->span.file;
            std::optional<uint32_t> begin = offset(*position, file);
            position->eat(" ");
            std::optional<uint32_t> scopeBegin = begin ? offset(*position, file) : std::nullopt;
            position->eat("-");
            std::optional<uint32_t> scopeEnd = scopeBegin ? offset(*position, file) : std::nullopt;
            if (!scopeEnd)
                return;
            slot.span = {file, *begin, *begin};
            slot.scope = {file, *scopeBegin, *scopeEnd};
            expectEnd(*position);
        }
        fn.slots.push_back(std::move(slot));
    }

    sema::Symbol* lookup(Cursor& cur, const std::string& name, const char* what) {
        auto found = symbols_.find(name);
        if (found == symbols_.end()) {
            error(cur.here(), std::string("reference to undeclared ") + what + " '" + name + "'");
            return nullptr;
        }
        return found->second;
    }

    std::optional<ValueId> value(Cursor& cur) {
        if (!cur.eat("v")) {
            error(cur.here(), "expected a value operand");
            return std::nullopt;
        }
        std::optional<uint64_t> id = cur.number();
        if (!id) {
            error(cur.here(), "expected a value id after 'v'");
            return std::nullopt;
        }
        return static_cast<ValueId>(*id);
    }

    /// Comma-separated `vN` operands to the end of the line, or until a
    /// trailing type operand.
    bool readArgs(Cursor& cur, Inst& inst) {
        while (cur.peek() == 'v') {
            std::optional<ValueId> one = value(cur);
            if (!one)
                return false;
            inst.args.push_back(*one);
            // Only consume the separator if another operand follows: several
            // instructions end in ", <type>", which is not an argument.
            Cursor attempt = cur;
            if (!attempt.eat(", ") || attempt.peek() != 'v')
                break;
            cur = attempt;
        }
        return true;
    }

    std::optional<Inst> readInst(Cursor& cur) {
        if (!cur.eat("  ")) {
            error(cur.here(), "expected an indented instruction");
            return std::nullopt;
        }
        Inst inst{};
        // A result, when there is one: "vN = ".
        if (cur.peek() == 'v') {
            Cursor lookahead = cur;
            std::optional<ValueId> result = value(lookahead);
            if (result && lookahead.eat(" = ")) {
                inst.result = *result;
                cur = lookahead;
            }
        }
        return readOp(cur, inst);
    }

    std::optional<Inst> readOp(Cursor& cur, Inst& inst) {
        if (cur.eat("const.")) {
            inst.op = Op::ConstInt;
            inst.type = type(cur);
            if (!inst.type || !cur.eat(" "))
                return std::nullopt;
            std::optional<uint64_t> imm = cur.number();
            if (!imm) {
                error(cur.here(), "expected an integer after 'const'");
                return std::nullopt;
            }
            inst.imm = *imm;
            return inst;
        }
        if (cur.eat("fconst.")) {
            inst.op = Op::ConstFloat;
            inst.type = type(cur);
            if (!inst.type || !cur.eat(" "))
                return std::nullopt;
            inst.fimm = std::strtod(std::string(cur.rest()).c_str(), nullptr);
            return inst;
        }
        if (cur.eat("str s")) {
            inst.op = Op::ConstString;
            std::optional<uint64_t> id = cur.number();
            if (!id) {
                error(cur.here(), "expected a string index");
                return std::nullopt;
            }
            inst.imm = *id;
            inst.type = out_.types.pointerTo(out_.types.prim(sema::PrimKind::U8));
            return inst;
        }
        if (cur.eat("icmp.")) {
            inst.op = Op::ICmp;
            return readCompare(cur, inst);
        }
        if (cur.eat("fcmp.")) {
            inst.op = Op::FCmp;
            return readCompare(cur, inst);
        }
        if (cur.eat("cast.")) {
            inst.op = Op::Cast;
            for (const auto& [name, kind] : castNames()) {
                Cursor attempt = cur;
                if (!attempt.eat(name))
                    continue;
                cur = attempt;
                inst.castKind = kind;
                if (!cur.eat("."))
                    return std::nullopt;
                inst.type = type(cur);
                if (!inst.type || !cur.eat(" ") || !readArgs(cur, inst))
                    return std::nullopt;
                if (kind == CastKind::IntCast) {
                    if (!cur.eat(", ")) {
                        error(cur.here(), "expected the source type of an int cast");
                        return std::nullopt;
                    }
                    inst.auxType = type(cur);
                    if (!inst.auxType)
                        return std::nullopt;
                }
                return inst;
            }
            error(cur.here(), "unknown cast kind");
            return std::nullopt;
        }
        for (const auto& [name, op] : typedOps()) {
            Cursor attempt = cur;
            if (!attempt.eat(name) || !attempt.eat("."))
                continue;
            cur = attempt;
            inst.op = op;
            inst.type = type(cur);
            if (!inst.type || !cur.eat(" ") || !readArgs(cur, inst))
                return std::nullopt;
            return inst;
        }
        if (cur.eat("slotaddr %")) {
            inst.op = Op::SlotAddr;
            std::optional<uint64_t> slot = cur.number();
            if (!slot) {
                error(cur.here(), "expected a slot index");
                return std::nullopt;
            }
            inst.imm = *slot;
            return inst;
        }
        if (cur.eat("globaladdr @")) {
            inst.op = Op::GlobalAddr;
            sema::Symbol* symbol = lookup(cur, std::string(cur.rest()), "global");
            if (!symbol)
                return std::nullopt;
            inst.symbol = symbol;
            inst.type = out_.types.pointerTo(symbol->type);
            return inst;
        }
        if (cur.eat("fnaddr @")) {
            inst.op = Op::FnAddr;
            sema::Symbol* symbol = lookup(cur, std::string(cur.rest()), "function");
            if (!symbol)
                return std::nullopt;
            inst.symbol = symbol;
            // A function value is its signature; the backend treats an `fn`
            // type as a pointer, so no extra indirection is added here.
            inst.type = symbol->type;
            return inst;
        }
        if (cur.eat("load.")) {
            inst.op = Op::Load;
            inst.type = type(cur);
            if (!inst.type || !cur.eat(" ") || !readArgs(cur, inst))
                return std::nullopt;
            return inst;
        }
        if (cur.eat("store ")) {
            inst.op = Op::Store;
            return readArgs(cur, inst) ? std::optional<Inst>(inst) : std::nullopt;
        }
        if (cur.eat("ptradd.")) {
            inst.op = Op::PtrAdd;
            inst.type = type(cur);
            if (!inst.type || !cur.eat(" ") || !readArgs(cur, inst))
                return std::nullopt;
            return inst;
        }
        if (cur.eat("fieldaddr ")) {
            inst.op = Op::FieldAddr;
            if (!readArgs(cur, inst))
                return std::nullopt;
            if (!cur.eat(", "))
                return std::nullopt;
            // "<type>.<index>", where the type itself may contain dots
            // ("Shape.Circle.0"), so the split is at the LAST dot, which must
            // be followed by digits only.
            std::string_view tail = cur.rest();
            size_t dot = tail.find_last_of('.');
            if (dot == std::string_view::npos ||
                tail.find_first_not_of("0123456789", dot + 1) != std::string_view::npos ||
                dot + 1 == tail.size()) {
                error(cur.here(), "expected '<type>.<index>' after a fieldaddr operand");
                return std::nullopt;
            }
            Cursor ownerCursor = cur.slice(dot);
            inst.auxType = type(ownerCursor);
            if (!inst.auxType)
                return std::nullopt;
            cur.advance(dot + 1);
            std::optional<uint64_t> field = cur.number();
            if (!field) {
                error(cur.here(), "expected a field index");
                return std::nullopt;
            }
            inst.imm = *field;
            return inst;
        }
        if (cur.eat("memcopy.")) {
            inst.op = Op::MemCopy;
            inst.type = type(cur);
            if (!inst.type || !cur.eat(" ") || !readArgs(cur, inst))
                return std::nullopt;
            return inst;
        }
        if (cur.eat("memzero.")) {
            inst.op = Op::MemZero;
            inst.type = type(cur);
            if (!inst.type || !cur.eat(" ") || !readArgs(cur, inst))
                return std::nullopt;
            return inst;
        }
        if (cur.eat("sizeof ")) {
            inst.op = Op::SizeOf;
            inst.auxType = type(cur);
            if (!inst.auxType)
                return std::nullopt;
            inst.type = out_.types.prim(sema::PrimKind::Usize);
            return inst;
        }
        if (cur.eat("calli ")) {
            inst.op = Op::CallIndirect;
            std::optional<ValueId> callee = value(cur);
            if (!callee || !cur.eat("("))
                return std::nullopt;
            inst.args.push_back(*callee);
            if (!cur.eat(")")) {
                if (!readArgs(cur, inst) || !cur.eat(")"))
                    return std::nullopt;
            }
            if (!cur.eat(", ")) {
                error(cur.here(), "expected the callee signature of an indirect call");
                return std::nullopt;
            }
            inst.auxType = type(cur);
            if (!inst.auxType)
                return std::nullopt;
            inst.type = inst.auxType->fnReturn;
            return inst;
        }
        if (cur.eat("call @")) {
            inst.op = Op::CallDirect;
            std::string callee(cur.until("("));
            sema::Symbol* symbol = lookup(cur, callee, "function");
            if (!symbol)
                return std::nullopt;
            inst.symbol = symbol;
            inst.type = symbol->type->fnReturn;
            cur.eat("(");
            if (!cur.eat(")")) {
                if (!readArgs(cur, inst) || !cur.eat(")"))
                    return std::nullopt;
            }
            return inst;
        }
        if (cur.eat("condbr ")) {
            inst.op = Op::CondBr;
            std::optional<ValueId> cond = value(cur);
            if (!cond || !cur.eat(", b"))
                return std::nullopt;
            inst.args.push_back(*cond);
            std::optional<uint64_t> thenBlock = cur.number();
            if (!thenBlock || !cur.eat(", b"))
                return std::nullopt;
            std::optional<uint64_t> elseBlock = cur.number();
            if (!elseBlock)
                return std::nullopt;
            inst.target0 = static_cast<BlockId>(*thenBlock);
            inst.target1 = static_cast<BlockId>(*elseBlock);
            return inst;
        }
        if (cur.eat("br b")) {
            inst.op = Op::Br;
            std::optional<uint64_t> target = cur.number();
            if (!target)
                return std::nullopt;
            inst.target0 = static_cast<BlockId>(*target);
            return inst;
        }
        if (cur.eat("ret ")) {
            inst.op = Op::Ret;
            return readArgs(cur, inst) ? std::optional<Inst>(inst) : std::nullopt;
        }
        if (cur.eat("ret")) {
            inst.op = Op::RetVoid;
            return inst;
        }
        if (cur.eat("unreachable")) {
            inst.op = Op::Unreachable;
            return inst;
        }
        error(cur.here(), "unknown MIR instruction");
        return std::nullopt;
    }

    std::optional<Inst> readCompare(Cursor& cur, Inst& inst) {
        for (const auto& [name, pred] : predNames()) {
            Cursor attempt = cur;
            if (!attempt.eat(name))
                continue;
            cur = attempt;
            inst.pred = pred;
            if (!cur.eat(" ") || !readArgs(cur, inst))
                return std::nullopt;
            inst.type = out_.types.boolType();
            return inst;
        }
        error(cur.here(), "unknown comparison predicate");
        return std::nullopt;
    }

    FileID file_;
    SourceManager& sources_;
    std::string_view text_;
    ParsedModule& out_;
    DiagnosticEngine& diags_;
    std::vector<Line> lines_;
    std::unordered_map<std::string, sema::Type*> named_;
    std::unordered_map<std::string, sema::Symbol*> symbols_;
    std::vector<std::pair<size_t, size_t>> bodies_; // header line -> function index
};

bool parse(FileID file, SourceManager& sources, ParsedModule& out, DiagnosticEngine& diags) {
    Parser parser(file, sources, out, diags);
    return parser.run();
}

} // namespace anvil::mir
