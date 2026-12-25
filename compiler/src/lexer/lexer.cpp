#include "anvil/lexer/lexer.hpp"

#include <algorithm>
#include <cassert>
#include <charconv>

namespace anvil {

namespace {

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isIdentStart(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}
bool isIdentChar(char c) { return isIdentStart(c) || isDigit(c); }

/// Digit value in bases up to 16, or -1.
int digitValue(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

} // namespace

Lexer::Lexer(const SourceManager& sm, FileID file, DiagnosticEngine& diags)
    : sm_(sm), diags_(diags), file_(file) {
    std::string_view text = sm.contents(file);
    base_ = text.data();
    cur_ = base_;
    end_ = base_ + text.size();
}

Token Lexer::make(TokenKind kind, uint32_t begin) {
    Token tok;
    tok.kind = kind;
    tok.span = spanFrom(begin);
    return tok;
}

bool Lexer::canEndStatement(TokenKind kind) {
    switch (kind) {
    case TokenKind::Identifier:
    case TokenKind::IntLit:
    case TokenKind::FloatLit:
    case TokenKind::StringLit:
    case TokenKind::CharLit:
    case TokenKind::KwTrue:
    case TokenKind::KwFalse:
    case TokenKind::KwReturn:
    case TokenKind::KwBreak:
    case TokenKind::KwContinue:
    case TokenKind::KwI8:
    case TokenKind::KwI16:
    case TokenKind::KwI32:
    case TokenKind::KwI64:
    case TokenKind::KwU8:
    case TokenKind::KwU16:
    case TokenKind::KwU32:
    case TokenKind::KwU64:
    case TokenKind::KwF32:
    case TokenKind::KwF64:
    case TokenKind::KwBool:
    case TokenKind::KwUsize:
    case TokenKind::KwIsize:
    case TokenKind::RParen:
    case TokenKind::RBracket:
    case TokenKind::RBrace:
    case TokenKind::Caret:
        return true;
    default:
        return false;
    }
}

std::vector<Token> Lexer::lexAll() {
    std::vector<Token> tokens;
    while (true) {
        tokens.push_back(next());
        if (tokens.back().kind == TokenKind::Eof)
            return tokens;
    }
}

void Lexer::skipLineComment() {
    while (!atEnd() && peek() != '\n')
        ++cur_;
}

void Lexer::handleForeignComment() {
    uint32_t begin = offset();
    bool block = peek(1) == '*';
    cur_ += 2;
    diags_
        .error(DiagCode::ForeignComment, spanFrom(begin),
               std::string("'") + (block ? "/*" : "//") + "' does not start a comment")
        .help(block ? "comments start with '#'; there are no block comments, so put a '#' on "
                      "every line"
                    : "comments start with '#'");
    if (!block) {
        skipLineComment();
        return;
    }
    while (!atEnd() && !(peek() == '*' && peek(1) == '/'))
        ++cur_;
    if (!atEnd())
        cur_ += 2;
}

void Lexer::handleInvalidCharacter() {
    uint32_t begin = offset();
    auto c = static_cast<unsigned char>(peek());
    // Consume a whole UTF-8 sequence so one bad character yields one diagnostic.
    uint32_t len = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
    for (uint32_t i = 0; i < len && !atEnd(); ++i)
        ++cur_;
    std::string message = (c >= 0x20 && c < 0x7F)
                              ? std::string("unexpected character '") + static_cast<char>(c) + "'"
                              : std::string("invalid character in source");
    diags_.error(DiagCode::UnexpectedCharacter, spanFrom(begin), std::move(message));
}

Token Lexer::next() {
    while (true) {
        if (atEnd()) {
            // End of file terminates a trailing statement, then reports Eof forever.
            if (canEndStatement(lastKind_)) {
                lastKind_ = TokenKind::Terminator;
                return make(TokenKind::Terminator, offset());
            }
            return make(TokenKind::Eof, offset());
        }

        char c = peek();

        if (c == ' ' || c == '\t' || c == '\r') {
            ++cur_;
            continue;
        }
        if (c == '\n') {
            uint32_t begin = offset();
            ++cur_;
            if (canEndStatement(lastKind_)) {
                lastKind_ = TokenKind::Terminator;
                return make(TokenKind::Terminator, begin);
            }
            continue;
        }
        if (c == '#') {
            skipLineComment();
            continue;
        }
        // Neither pair can occur in a valid program: there is no prefix '/' or '*'.
        if (c == '/' && (peek(1) == '/' || peek(1) == '*')) {
            handleForeignComment();
            continue;
        }

        Token tok;
        if (isIdentStart(c)) {
            tok = lexIdentifierOrKeyword();
        } else if (isDigit(c)) {
            tok = lexNumber();
        } else if (c == '"') {
            tok = lexString();
        } else if (c == '\'') {
            tok = lexChar();
        } else {
            uint32_t begin = offset();
            TokenKind kind;
            switch (c) {
            case ';':
                ++cur_;
                kind = TokenKind::Terminator;
                break;
            case ':':
                ++cur_;
                if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::ColonEq;
                } else if (peek() == ':') {
                    ++cur_;
                    kind = TokenKind::ColonColon;
                } else {
                    kind = TokenKind::Colon;
                }
                break;
            case '=':
                ++cur_;
                if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::EqEq;
                } else {
                    kind = TokenKind::Assign;
                }
                break;
            case '+':
                ++cur_;
                if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::PlusEq;
                } else {
                    kind = TokenKind::Plus;
                }
                break;
            case '-':
                ++cur_;
                if (peek() == '>') {
                    ++cur_;
                    kind = TokenKind::Arrow;
                } else if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::MinusEq;
                } else {
                    kind = TokenKind::Minus;
                }
                break;
            case '*':
                ++cur_;
                if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::StarEq;
                } else {
                    kind = TokenKind::Star;
                }
                break;
            case '/':
                ++cur_;
                if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::SlashEq;
                } else {
                    kind = TokenKind::Slash;
                }
                break;
            case '%':
                ++cur_;
                if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::PercentEq;
                } else {
                    kind = TokenKind::Percent;
                }
                break;
            case '.':
                ++cur_;
                if (peek() == '.') {
                    ++cur_;
                    kind = TokenKind::DotDot;
                } else {
                    kind = TokenKind::Dot;
                }
                break;
            case '<':
                ++cur_;
                if (peek() == '<') {
                    ++cur_;
                    if (peek() == '=') {
                        ++cur_;
                        kind = TokenKind::ShlEq;
                    } else {
                        kind = TokenKind::Shl;
                    }
                } else if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::LtEq;
                } else {
                    kind = TokenKind::Lt;
                }
                break;
            case '>':
                ++cur_;
                if (peek() == '>') {
                    ++cur_;
                    if (peek() == '=') {
                        ++cur_;
                        kind = TokenKind::ShrEq;
                    } else {
                        kind = TokenKind::Shr;
                    }
                } else if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::GtEq;
                } else {
                    kind = TokenKind::Gt;
                }
                break;
            case '&':
                ++cur_;
                if (peek() == '&') {
                    ++cur_;
                    kind = TokenKind::AndAnd;
                } else if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::AmpEq;
                } else {
                    kind = TokenKind::Amp;
                }
                break;
            case '|':
                ++cur_;
                if (peek() == '|') {
                    ++cur_;
                    kind = TokenKind::OrOr;
                } else if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::PipeEq;
                } else {
                    kind = TokenKind::Pipe;
                }
                break;
            case '~':
                ++cur_;
                if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::TildeEq;
                } else {
                    kind = TokenKind::Tilde;
                }
                break;
            case '!':
                ++cur_;
                if (peek() == '=') {
                    ++cur_;
                    kind = TokenKind::NotEq;
                } else {
                    kind = TokenKind::Bang;
                }
                break;
            case '^':
                ++cur_;
                kind = TokenKind::Caret;
                break;
            case ',':
                ++cur_;
                kind = TokenKind::Comma;
                break;
            case '(':
                ++cur_;
                kind = TokenKind::LParen;
                break;
            case ')':
                ++cur_;
                kind = TokenKind::RParen;
                break;
            case '[':
                ++cur_;
                kind = TokenKind::LBracket;
                break;
            case ']':
                ++cur_;
                kind = TokenKind::RBracket;
                break;
            case '{':
                ++cur_;
                kind = TokenKind::LBrace;
                break;
            case '}':
                ++cur_;
                kind = TokenKind::RBrace;
                break;
            default:
                handleInvalidCharacter();
                continue;
            }
            tok = make(kind, begin);
        }

        lastKind_ = tok.kind;
        return tok;
    }
}

Token Lexer::lexIdentifierOrKeyword() {
    uint32_t begin = offset();
    while (!atEnd() && isIdentChar(peek()))
        ++cur_;
    std::string_view text = sm_.text(spanFrom(begin));
    TokenKind kind = TokenKind::Identifier;
    if (auto kw = keywordKind(text))
        kind = *kw;
    Token tok = make(kind, begin);
    if (kind == TokenKind::KwTrue)
        tok.intValue = 1;
    return tok;
}

Token Lexer::lexNumber() {
    uint32_t begin = offset();
    bool reported = false;
    auto reportOnce = [&](Span span, std::string message, std::string help = {},
                          DiagCode code = DiagCode::InvalidNumber) {
        if (!reported) {
            diags_.error(code, span, std::move(message)).help(std::move(help));
            reported = true;
        }
    };

    uint64_t value = 0;
    bool overflow = false;

    // Consumes a run of digits/underscores in `base`. Underscores must sit between
    // digits (D-0005). Returns whether at least one digit was consumed.
    auto digitRun = [&](int base) -> bool {
        bool any = false;
        bool lastWasDigit = false;
        while (!atEnd()) {
            char c = peek();
            if (c == '_') {
                int follow = digitValue(peek(1));
                if (!lastWasDigit || follow < 0 || follow >= base)
                    reportOnce(Span{file_, offset(), offset() + 1},
                               "'_' in a numeric literal must sit between digits");
                lastWasDigit = false;
                ++cur_;
                continue;
            }
            int dv = digitValue(c);
            if (dv < 0 || dv >= base)
                break;
            any = true;
            lastWasDigit = true;
            auto ub = static_cast<uint64_t>(base);
            auto uv = static_cast<uint64_t>(dv);
            if (value > (UINT64_MAX - uv) / ub)
                overflow = true;
            else
                value = value * ub + uv;
            ++cur_;
        }
        return any;
    };

    bool isFloat = false;
    double floatValue = 0.0;

    if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'o' || peek(1) == 'b')) {
        char prefix = peek(1);
        int base = (prefix == 'x') ? 16 : (prefix == 'o') ? 8 : 2;
        cur_ += 2;
        if (!digitRun(base))
            reportOnce(spanFrom(begin), std::string("expected digits after '0") + prefix + "'");
    } else {
        digitRun(10);
        if (peek() == '.' && isDigit(peek(1))) {
            // A '.' not followed by a digit is left alone: `1..5` is IntLit DotDot IntLit,
            // and `5.` is IntLit Dot (never a float; LANGUAGE_REFERENCE.md §2.6).
            isFloat = true;
            ++cur_;
            digitRun(10);
        }
        if (peek() == 'e' || peek() == 'E') {
            char after = peek(1);
            bool validExponent =
                isDigit(after) || ((after == '+' || after == '-') && isDigit(peek(2)));
            isFloat = true;
            ++cur_; // 'e'
            if (validExponent) {
                if (!isDigit(peek()))
                    ++cur_; // sign
                digitRun(10);
            } else {
                reportOnce(spanFrom(begin), "exponent requires at least one digit");
            }
        }
        if (isFloat) {
            std::string cleaned;
            std::string_view raw = sm_.text(spanFrom(begin));
            cleaned.reserve(raw.size());
            for (char rc : raw)
                if (rc != '_')
                    cleaned += rc;
            std::from_chars(cleaned.data(), cleaned.data() + cleaned.size(), floatValue);
        }
    }

    // Trailing junk: a digit invalid for the base (0b12) or a letter run (10px).
    if (!atEnd() && isIdentChar(peek())) {
        uint32_t junkBegin = offset();
        bool startsWithDigit = isDigit(peek());
        while (!atEnd() && isIdentChar(peek()))
            ++cur_;
        std::string junk(sm_.text(Span{file_, junkBegin, offset()}));
        if (startsWithDigit)
            reportOnce(Span{file_, junkBegin, offset()},
                       std::string("invalid digit '") + junk[0] + "' in numeric literal");
        else
            reportOnce(Span{file_, junkBegin, offset()},
                       "numeric literals take no suffix (found '" + junk + "')",
                       "give the variable a type instead, as in 'x: i64 = 10'");
    }

    if (!isFloat && overflow)
        reportOnce(spanFrom(begin), "integer literal too large for u64",
                   "the largest value is 18446744073709551615", DiagCode::IntegerTooLarge);

    Token tok = make(isFloat ? TokenKind::FloatLit : TokenKind::IntLit, begin);
    tok.intValue = overflow ? UINT64_MAX : value;
    tok.floatValue = floatValue;
    return tok;
}

void Lexer::lexEscape(std::string& out) {
    char c = *cur_++;
    if (c != '\\') {
        out += c;
        return;
    }
    if (atEnd() || peek() == '\n')
        return; // caller reports the unterminated literal
    uint32_t escBegin = offset() - 1;
    char e = *cur_++;
    switch (e) {
    case 'n':
        out += '\n';
        return;
    case 't':
        out += '\t';
        return;
    case 'r':
        out += '\r';
        return;
    case '0':
        out += '\0';
        return;
    case '\\':
        out += '\\';
        return;
    case '"':
        out += '"';
        return;
    case '\'':
        out += '\'';
        return;
    case 'x': {
        int hi = digitValue(peek());
        int lo = digitValue(peek(1));
        if (hi < 0 || hi >= 16 || lo < 0 || lo >= 16) {
            diags_
                .error(DiagCode::InvalidEscape, Span{file_, escBegin, offset()},
                       "\\x escape requires two hex digits")
                .help("pad with a zero, as in '\\x0A'");
            return;
        }
        cur_ += 2;
        out += static_cast<char>(hi * 16 + lo);
        return;
    }
    default:
        diags_
            .error(DiagCode::InvalidEscape, Span{file_, escBegin, offset()},
                   std::string("unknown escape sequence '\\") + e + "'")
            .help("to write a backslash itself, double it: '\\\\'");
        out += e; // best effort so downstream sees something plausible
        return;
    }
}

Token Lexer::lexString() {
    uint32_t begin = offset();
    ++cur_; // opening quote
    std::string value;
    while (true) {
        if (atEnd() || peek() == '\n') {
            diags_
                .error(DiagCode::UnterminatedString, spanFrom(begin), "unterminated string literal")
                .help("close it with '\"' on the same line; a line break is written '\\n'");
            break;
        }
        if (peek() == '"') {
            ++cur_;
            break;
        }
        lexEscape(value);
    }
    Token tok = make(TokenKind::StringLit, begin);
    tok.stringValue = std::move(value);
    return tok;
}

Token Lexer::lexChar() {
    uint32_t begin = offset();
    ++cur_; // opening quote
    std::string value;
    int logicalChars = 0;
    bool terminated = false;
    while (true) {
        if (atEnd() || peek() == '\n')
            break;
        if (peek() == '\'') {
            ++cur_;
            terminated = true;
            break;
        }
        lexEscape(value);
        ++logicalChars;
    }

    Span span = spanFrom(begin);
    bool nonAscii = std::any_of(value.begin(), value.end(), [](char b) {
        return static_cast<unsigned char>(b) >= 0x80;
    });
    if (!terminated)
        diags_.error(DiagCode::InvalidCharLiteral, span, "unterminated character literal");
    else if (logicalChars == 0)
        diags_.error(DiagCode::InvalidCharLiteral, span, "empty character literal");
    else if (nonAscii)
        diags_.error(DiagCode::InvalidCharLiteral, span,
                     "character literal must be a single ASCII character or escape");
    else if (logicalChars > 1)
        diags_
            .error(DiagCode::InvalidCharLiteral, span,
                   "character literal contains more than one character")
            .help("text goes in double quotes: \"...\"");

    Token tok = make(TokenKind::CharLit, begin);
    tok.intValue = (value.size() == 1) ? static_cast<uint8_t>(value[0]) : 0;
    return tok;
}

} // namespace anvil
