#include "format.hpp"

#include "anvil/lexer/lexer.hpp"
#include "anvil/parser/parser.hpp"

#include <algorithm>
#include <cassert>
#include <vector>

namespace anvil::tool {

namespace {

using K = TokenKind;

constexpr int kIndent = 4;

bool isOpener(K k) {
    return k == K::LParen || k == K::LBracket || k == K::LBrace;
}
bool isCloser(K k) {
    return k == K::RParen || k == K::RBracket || k == K::RBrace;
}

bool isPrimitive(K k) {
    return k >= K::KwI8 && k <= K::KwIsize;
}

/// Can this token be the end of a value or a type? Decides whether a following '-',
/// '&', '(' or '[' is an operator on it or starts something new.
bool endsOperand(K k) {
    switch (k) {
    case K::Identifier:
    case K::IntLit:
    case K::FloatLit:
    case K::StringLit:
    case K::CharLit:
    case K::KwTrue:
    case K::KwFalse:
    case K::RParen:
    case K::RBracket:
    case K::RBrace:
    case K::Caret:
        return true;
    default:
        return isPrimitive(k);
    }
}

/// One output line: code, then an optional trailing comment.
struct Line {
    int indent = 0;
    std::string code;
    std::string comment;
    size_t constName = 0;      // length of NAME in a 'NAME :: value' constant, else 0
    size_t commentColumn = 0;  // where the comment was in the source
    bool continuation = false; // a comment carrying on the trailing one above it
    bool blank() const { return code.empty() && comment.empty(); }
};

class Formatter {
  public:
    Formatter(const SourceManager& sources, FileID file, const std::vector<Token>& tokens)
        : source_(sources.contents(file)), tokens_(tokens) {}

    std::string run() {
        uint32_t end = 0; // where the previous token stopped
        for (const Token& token : tokens_) {
            gap(source_.substr(end, token.span.begin - end));
            end = token.span.end;
            if (token.kind == K::Eof)
                break;
            if (token.kind == K::Terminator) {
                terminator(token);
                // A newline terminator is whitespace; let the next gap see it.
                if (source_.substr(token.span.begin, 1) == "\n")
                    end = token.span.begin;
                continue;
            }
            emit(token);
        }
        return render();
    }

  private:
    struct Bracket {
        K kind;
        int lineIndent; // what the closing bracket lines up with
    };

    std::string_view source_;
    const std::vector<Token>& tokens_;
    std::vector<Line> lines_{Line{}};
    std::vector<Bracket> brackets_;
    /// Bracket depths of 'if', 'fn' etc. whose '{' has not come yet: that '{' opens a
    /// block even when a type or variable name stands right before it.
    std::vector<size_t> headers_;
    K last_ = K::Terminator; // the previous token that was written
    bool lastWasPrefix_ = false;
    bool statementEnded_ = true;
    bool pendingSemicolon_ = false;
    int statementIndent_ = 0; // of the line the current statement started on

    Line& line() { return lines_.back(); }
    int innerIndent() const { return brackets_.empty() ? 0 : brackets_.back().lineIndent + 1; }

    void newLine() {
        if (!line().blank() || lines_.size() == 1 || !lines_[lines_.size() - 2].blank())
            lines_.push_back(Line{});
    }

    /// Text between two tokens: spaces, newlines and comments.
    void gap(std::string_view text) {
        size_t pos = 0;
        while (pos < text.size()) {
            if (text[pos] == '\n') {
                pendingSemicolon_ = false; // a ';' at the end of a line says nothing
                newLine();
                ++pos;
            } else if (text[pos] == '#') {
                size_t end = std::min(text.find('\n', pos), text.size());
                std::string comment(text.substr(pos, end - pos));
                comment.erase(comment.find_last_not_of(" \t\r") + 1);
                size_t offset = static_cast<size_t>(text.data() - source_.data()) + pos;
                size_t lineStart = source_.rfind('\n', offset);
                line().commentColumn =
                    offset - (lineStart == std::string_view::npos ? 0 : lineStart + 1);
                if (line().code.empty()) {
                    line().indent = innerIndent();
                    const Line* above = lines_.size() > 1 ? &lines_[lines_.size() - 2] : nullptr;
                    line().continuation = above && !above->comment.empty() &&
                                          (!above->code.empty() || above->continuation) &&
                                          above->commentColumn == line().commentColumn;
                }
                line().comment = std::move(comment);
                pendingSemicolon_ = false;
                pos = end;
            } else {
                ++pos;
            }
        }
    }

    void terminator(const Token& token) {
        statementEnded_ = true;
        while (!headers_.empty() && headers_.back() >= brackets_.size())
            headers_.pop_back();
        pendingSemicolon_ = token.span.length() == 1 && source_[token.span.begin] == ';';
    }

    void emit(const Token& token) {
        K kind = token.kind;
        std::string_view text = source_.substr(token.span.begin, token.span.length());
        bool header = kind == K::LBrace && !headers_.empty() && headers_.back() == brackets_.size();
        bool structLiteral = kind == K::LBrace && last_ == K::Identifier && !header;

        if (line().code.empty()) {
            line().indent = indentFor(kind);
        } else if (pendingSemicolon_) {
            line().code += kind == K::RBrace ? " " : "; ";
        } else if (needsSpace(kind, structLiteral)) {
            line().code += ' ';
        }
        pendingSemicolon_ = false;
        if (statementEnded_ || last_ == K::LBrace)
            statementIndent_ = line().indent;
        // 'NAME ::' opening a top-level line; a function or type keeps its own shape.
        if (kind == K::ColonColon && brackets_.empty())
            line().constName = line().code.size() - 1;
        else if (last_ == K::ColonColon && (kind == K::KwFn || kind == K::KwExtern ||
                                            kind == K::KwStruct || kind == K::KwChoice))
            line().constName = 0;
        line().code += text;

        lastWasPrefix_ = isPrefix(kind);
        if (header)
            headers_.pop_back();
        if (isOpener(kind)) {
            // A block belongs to its statement, even when the header took several lines.
            brackets_.push_back({kind, header ? statementIndent_ : line().indent});
        } else if (isCloser(kind)) {
            if (!brackets_.empty()) {
                if (kind == K::RBrace)
                    statementIndent_ = brackets_.back().lineIndent; // for '} else if ... {'
                brackets_.pop_back();
            }
            dropHeadersDeeperThan(brackets_.size());
        } else if (kind == K::KwIf || kind == K::KwWhile || kind == K::KwFor ||
                   kind == K::KwMatch || kind == K::KwFn) {
            if (headers_.empty() || headers_.back() != brackets_.size())
                headers_.push_back(brackets_.size());
        } else if ((kind == K::Assign || kind == K::Comma) && !headers_.empty() &&
                   headers_.back() == brackets_.size()) {
            headers_.pop_back(); // that 'fn' was a type, not a function
        }
        last_ = kind;
        statementEnded_ = false;
    }

    void dropHeadersDeeperThan(size_t depth) {
        while (!headers_.empty() && headers_.back() > depth)
            headers_.pop_back();
    }

    int indentFor(K kind) const {
        if (isCloser(kind) && !brackets_.empty())
            return brackets_.back().lineIndent;
        int indent = innerIndent();
        bool inList = !brackets_.empty() && brackets_.back().kind != K::LBrace;
        bool continues = !statementEnded_ && !isOpener(last_) && last_ != K::Comma &&
                         last_ != K::RBrace && last_ != K::Terminator;
        return continues && !inList ? indent + 1 : indent;
    }

    /// '-x', '!x', '~x', '&x', and the '^' of a pointer type.
    bool isPrefix(K kind) const {
        switch (kind) {
        case K::Bang:
            return true;
        case K::Minus:
        case K::Tilde:
        case K::Amp:
        case K::Caret:
            return lastWasPrefix_ || statementEnded_ || !endsOperand(last_);
        default:
            return false;
        }
    }

    bool needsSpace(K next, bool structLiteral) const {
        if (next == K::RBrace)
            return last_ != K::LBrace;
        if (last_ == K::LBrace)
            return true;
        if (next == K::LBrace)
            return !structLiteral;
        if (lastWasPrefix_)
            return false;
        switch (next) {
        case K::Comma:
        case K::Colon:
        case K::RParen:
        case K::RBracket:
        case K::Dot:
        case K::DotDot:
            return false;
        case K::LParen:
            if (last_ == K::KwFn || last_ == K::KwCast || last_ == K::KwSizeof)
                return false;
            break;
        default:
            break;
        }
        if (last_ == K::LParen || last_ == K::LBracket || last_ == K::Dot || last_ == K::DotDot)
            return false;
        // Calls, indexing and dereference attach to what they apply to.
        if ((next == K::LParen || next == K::LBracket || next == K::Caret) && endsOperand(last_))
            return false;
        // '[4]i32', '[]^T', 'a[i]^': nothing but a type or '^' follows ']' or '^'
        // directly, except operators, which are handled by falling through.
        if (last_ == K::RBracket || last_ == K::Caret)
            return !(next == K::Identifier || next == K::KwFn || isPrimitive(next));
        return true;
    }

    std::string render() {
        while (!lines_.empty() && lines_.back().blank())
            lines_.pop_back();
        std::vector<Line> kept;
        for (Line& l : lines_) {
            if (l.blank()) {
                if (kept.empty() || opensBlock(kept.back()))
                    continue;
            } else if (!kept.empty() && kept.back().blank() && !l.code.empty() &&
                       l.code[0] == '}') {
                kept.pop_back();
            }
            kept.push_back(std::move(l));
        }

        alignConstants(kept);

        std::string out;
        for (size_t i = 0; i < kept.size(); ++i) {
            // Trailing comments on neighbouring lines share a column.
            size_t end = i, column = 0;
            while (end < kept.size() && hasTrailingComment(kept[end])) {
                column = std::max(column, width(kept[end]));
                ++end;
            }
            for (; i < end; ++i)
                write(out, kept[i], column + 2 - width(kept[i]));
            if (i < kept.size())
                write(out, kept[i], 0);
        }
        return out;
    }

    static bool hasTrailingComment(const Line& l) {
        return !l.comment.empty() && (!l.code.empty() || l.continuation);
    }

    /// Neighbouring constants read as a table, so their '::' line up.
    static void alignConstants(std::vector<Line>& lines) {
        for (size_t i = 0; i < lines.size();) {
            size_t end = i, longest = 0;
            while (end < lines.size() && (lines[end].constName > 0 || lines[end].continuation)) {
                longest = std::max(longest, lines[end].constName);
                ++end;
            }
            for (size_t k = i; k < end; ++k)
                if (lines[k].constName > 0)
                    lines[k].code.insert(lines[k].constName, longest - lines[k].constName, ' ');
            i = std::max(end, i + 1);
        }
    }

    static bool opensBlock(const Line& l) { return !l.code.empty() && l.code.back() == '{'; }

    /// Columns, counting a UTF-8 sequence as one.
    static size_t width(const Line& l) {
        size_t columns = static_cast<size_t>(l.indent) * kIndent;
        for (char c : l.code)
            columns += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
        return columns;
    }

    static void write(std::string& out, const Line& l, size_t commentPadding) {
        if (!l.blank())
            out += std::string(static_cast<size_t>(l.indent) * kIndent, ' ') + l.code +
                   std::string(commentPadding, ' ') + l.comment;
        out += '\n';
    }
};

/// The formatter may only touch what lies between tokens. Checked on every run, so a
/// formatter bug can never change a program.
bool sameTokens(std::string_view before, const std::vector<Token>& a, std::string_view after,
                const std::vector<Token>& b) {
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].kind != b[i].kind)
            return false;
        if (a[i].kind != K::Terminator && before.substr(a[i].span.begin, a[i].span.length()) !=
                                              after.substr(b[i].span.begin, b[i].span.length()))
            return false;
    }
    return true;
}

size_t countComments(std::string_view text, const std::vector<Token>& tokens) {
    size_t count = 0;
    uint32_t end = 0;
    for (const Token& token : tokens) {
        std::string_view gap = text.substr(end, token.span.begin - end);
        for (size_t pos = gap.find('#'); pos != std::string_view::npos; pos = gap.find('#', pos)) {
            ++count;
            pos = std::min(gap.find('\n', pos), gap.size());
        }
        end = token.span.end;
    }
    return count;
}

} // namespace

std::optional<std::string> formatSource(SourceManager& sources, FileID file,
                                        DiagnosticEngine& diags) {
    Parser(sources, file, diags).parseFile();
    if (diags.hadError())
        return std::nullopt;
    std::vector<Token> tokens = Lexer(sources, file, diags).lexAll();
    std::string formatted = Formatter(sources, file, tokens).run();

    SourceManager check;
    DiagnosticEngine checkDiags(check);
    FileID again = check.addFile("formatted", formatted);
    std::vector<Token> result = Lexer(check, again, checkDiags).lexAll();
    if (!sameTokens(sources.contents(file), tokens, formatted, result) ||
        countComments(sources.contents(file), tokens) != countComments(formatted, result)) {
        diags.error(DiagCode::FormatterBug, Span{file, 0, 0},
                    "the formatter would have changed this program, so the file was left alone");
        return std::nullopt;
    }
    return formatted;
}

} // namespace anvil::tool
