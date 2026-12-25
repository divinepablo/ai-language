#include "catch_amalgamated.hpp"

#include "anvil/lexer/lexer.hpp"

#include <string>
#include <vector>

using namespace anvil;
using namespace std::string_literals;
using K = TokenKind;

namespace {

/// Lexes a whole source string and keeps everything a test might inspect.
struct Lexed {
    SourceManager sm;
    DiagnosticEngine diags{sm};
    FileID file;
    std::vector<Token> tokens;

    explicit Lexed(std::string src) {
        file = sm.addFile("test.anv", std::move(src));
        Lexer lexer(sm, file, diags);
        tokens = lexer.lexAll();
    }

    std::vector<K> kinds() const {
        std::vector<K> out;
        out.reserve(tokens.size());
        for (const Token& t : tokens)
            out.push_back(t.kind);
        return out;
    }
};

std::vector<K> kindsOf(const std::string& src) { return Lexed(src).kinds(); }

} // namespace

// ---------------------------------------------------------------------------
// Keywords and identifiers
// ---------------------------------------------------------------------------

TEST_CASE("every keyword lexes to its kind", "[lexer]") {
    const std::pair<const char*, K> table[] = {
        {"module", K::KwModule},     {"use", K::KwUse},       {"fn", K::KwFn},
        {"struct", K::KwStruct},     {"choice", K::KwChoice}, {"extern", K::KwExtern},
        {"return", K::KwReturn},     {"if", K::KwIf},         {"else", K::KwElse},
        {"while", K::KwWhile},       {"for", K::KwFor},       {"in", K::KwIn},
        {"match", K::KwMatch},       {"break", K::KwBreak},   {"continue", K::KwContinue},
        {"true", K::KwTrue},         {"false", K::KwFalse},   {"cast", K::KwCast},        {"sizeof", K::KwSizeof},
        {"i8", K::KwI8},
        {"i16", K::KwI16},           {"i32", K::KwI32},       {"i64", K::KwI64},
        {"u8", K::KwU8},             {"u16", K::KwU16},       {"u32", K::KwU32},
        {"u64", K::KwU64},           {"f32", K::KwF32},       {"f64", K::KwF64},
        {"bool", K::KwBool},         {"usize", K::KwUsize},   {"isize", K::KwIsize},
    };
    for (auto [text, kind] : table) {
        Lexed lx{text};
        INFO("keyword: " << text);
        REQUIRE(lx.tokens[0].kind == kind);
        REQUIRE_FALSE(lx.diags.hadError());
    }
}

TEST_CASE("identifiers, including keyword-prefixed ones", "[lexer]") {
    Lexed lx("foo _bar x1 iffy i32x Struct returned");
    REQUIRE(lx.kinds() == std::vector<K>{K::Identifier, K::Identifier, K::Identifier,
                                         K::Identifier, K::Identifier, K::Identifier,
                                         K::Identifier, K::Terminator, K::Eof});
    REQUIRE(lx.sm.text(lx.tokens[4].span) == "i32x");
    REQUIRE_FALSE(lx.diags.hadError());
}

TEST_CASE("empty file lexes to Eof only", "[lexer]") {
    REQUIRE(kindsOf("") == std::vector<K>{K::Eof});
    REQUIRE(kindsOf("\n\n  \n") == std::vector<K>{K::Eof});
}

// ---------------------------------------------------------------------------
// Operators and punctuation (maximal munch)
// ---------------------------------------------------------------------------

TEST_CASE("colon family", "[lexer]") {
    REQUIRE(kindsOf(":= :: :") == std::vector<K>{K::ColonEq, K::ColonColon, K::Colon, K::Eof});
}

TEST_CASE("angle bracket family", "[lexer]") {
    REQUIRE(kindsOf("<<= << <= <") == std::vector<K>{K::ShlEq, K::Shl, K::LtEq, K::Lt, K::Eof});
    REQUIRE(kindsOf(">>= >> >= >") == std::vector<K>{K::ShrEq, K::Shr, K::GtEq, K::Gt, K::Eof});
}

TEST_CASE("minus family", "[lexer]") {
    REQUIRE(kindsOf("-> -= -") == std::vector<K>{K::Arrow, K::MinusEq, K::Minus, K::Eof});
}

TEST_CASE("dot family", "[lexer]") {
    REQUIRE(kindsOf(".. .") == std::vector<K>{K::DotDot, K::Dot, K::Eof});
}

TEST_CASE("ampersand and pipe families", "[lexer]") {
    REQUIRE(kindsOf("&& &= &") == std::vector<K>{K::AndAnd, K::AmpEq, K::Amp, K::Eof});
    REQUIRE(kindsOf("|| |= |") == std::vector<K>{K::OrOr, K::PipeEq, K::Pipe, K::Eof});
}

TEST_CASE("equals, bang, tilde families", "[lexer]") {
    REQUIRE(kindsOf("== =") == std::vector<K>{K::EqEq, K::Assign, K::Eof});
    REQUIRE(kindsOf("!= !") == std::vector<K>{K::NotEq, K::Bang, K::Eof});
    REQUIRE(kindsOf("~= ~") == std::vector<K>{K::TildeEq, K::Tilde, K::Eof});
}

TEST_CASE("arithmetic operators and compound assignment", "[lexer]") {
    REQUIRE(kindsOf("+ - * / % += -= *= /= %=") ==
            std::vector<K>{K::Plus, K::Minus, K::Star, K::Slash, K::Percent, K::PlusEq,
                           K::MinusEq, K::StarEq, K::SlashEq, K::PercentEq, K::Eof});
}

TEST_CASE("brackets, comma, caret", "[lexer]") {
    REQUIRE(kindsOf("( ) [ ] { }") == std::vector<K>{K::LParen, K::RParen, K::LBracket,
                                                     K::RBracket, K::LBrace, K::RBrace,
                                                     K::Terminator, K::Eof});
    REQUIRE(kindsOf("a, b") ==
            std::vector<K>{K::Identifier, K::Comma, K::Identifier, K::Terminator, K::Eof});
    // '^' is postfix deref, so it can end a statement.
    REQUIRE(kindsOf("p^") == std::vector<K>{K::Identifier, K::Caret, K::Terminator, K::Eof});
}

// ---------------------------------------------------------------------------
// Integer literals
// ---------------------------------------------------------------------------

TEST_CASE("integer literal values", "[lexer]") {
    const std::pair<const char*, uint64_t> table[] = {
        {"0", 0},
        {"42", 42},
        {"1_000_000", 1000000},
        {"0xFF", 255},
        {"0xff_ff", 65535},
        {"0o755", 493},
        {"0b1010", 10},
        {"18446744073709551615", UINT64_MAX},
    };
    for (auto [text, expected] : table) {
        Lexed lx{text};
        INFO("literal: " << text);
        REQUIRE(lx.tokens[0].kind == K::IntLit);
        REQUIRE(lx.tokens[0].intValue == expected);
        REQUIRE_FALSE(lx.diags.hadError());
    }
}

TEST_CASE("integer literal too large", "[lexer]") {
    Lexed lx("0xFFFFFFFFFFFFFFFFF"); // 17 hex digits
    REQUIRE(lx.tokens[0].kind == K::IntLit);
    REQUIRE(lx.tokens[0].intValue == UINT64_MAX);
    REQUIRE(lx.diags.errorCount() == 1);
    REQUIRE(lx.diags.diagnostics()[0].message == "integer literal too large for u64");
}

TEST_CASE("hex prefix without digits", "[lexer]") {
    Lexed lx("0x");
    REQUIRE(lx.diags.errorCount() == 1);
    REQUIRE(lx.diags.diagnostics()[0].message == "expected digits after '0x'");
}

TEST_CASE("invalid digit for base is located precisely", "[lexer]") {
    Lexed lx("0b12");
    REQUIRE(lx.diags.errorCount() == 1);
    const Diagnostic& d = lx.diags.diagnostics()[0];
    REQUIRE(d.message == "invalid digit '2' in numeric literal");
    REQUIRE(d.span.begin == 3);
    REQUIRE(d.span.end == 4);
}

TEST_CASE("misplaced underscores", "[lexer]") {
    for (const char* bad : {"1__2", "1_", "0x_1"}) {
        Lexed lx{bad};
        INFO("literal: " << bad);
        REQUIRE(lx.diags.errorCount() == 1);
        REQUIRE(lx.diags.diagnostics()[0].message ==
                "'_' in a numeric literal must sit between digits");
    }
}

TEST_CASE("numeric suffixes are rejected", "[lexer]") {
    Lexed lx("10px");
    REQUIRE(lx.diags.errorCount() == 1);
    REQUIRE(lx.diags.diagnostics()[0].message == "numeric literals take no suffix (found 'px')");
}

// ---------------------------------------------------------------------------
// Float literals
// ---------------------------------------------------------------------------

TEST_CASE("float literal values", "[lexer]") {
    Lexed a("3.14");
    REQUIRE(a.tokens[0].kind == K::FloatLit);
    REQUIRE(a.tokens[0].floatValue == Catch::Approx(3.14));

    Lexed b("1e5");
    REQUIRE(b.tokens[0].kind == K::FloatLit);
    REQUIRE(b.tokens[0].floatValue == 100000.0);

    Lexed c("1.5e-3");
    REQUIRE(c.tokens[0].kind == K::FloatLit);
    REQUIRE(c.tokens[0].floatValue == Catch::Approx(0.0015));

    Lexed d("2E+10");
    REQUIRE(d.tokens[0].kind == K::FloatLit);
    REQUIRE(d.tokens[0].floatValue == 20000000000.0);

    Lexed e("1_000.5");
    REQUIRE(e.tokens[0].kind == K::FloatLit);
    REQUIRE(e.tokens[0].floatValue == 1000.5);
}

TEST_CASE("range does not lex as float", "[lexer]") {
    Lexed lx("1..5");
    REQUIRE(lx.kinds() == std::vector<K>{K::IntLit, K::DotDot, K::IntLit, K::Terminator, K::Eof});
    REQUIRE(lx.tokens[0].intValue == 1);
    REQUIRE(lx.tokens[2].intValue == 5);
    REQUIRE_FALSE(lx.diags.hadError());
}

TEST_CASE("trailing dot is not a float", "[lexer]") {
    REQUIRE(kindsOf("5.") == std::vector<K>{K::IntLit, K::Dot, K::Eof});
}

TEST_CASE("exponent without digits", "[lexer]") {
    Lexed lx("1e");
    REQUIRE(lx.tokens[0].kind == K::FloatLit);
    REQUIRE(lx.diags.errorCount() == 1);
    REQUIRE(lx.diags.diagnostics()[0].message == "exponent requires at least one digit");
}

// ---------------------------------------------------------------------------
// String literals
// ---------------------------------------------------------------------------

TEST_CASE("plain and escaped strings", "[lexer]") {
    Lexed a("\"hello\"");
    REQUIRE(a.tokens[0].kind == K::StringLit);
    REQUIRE(a.tokens[0].stringValue == "hello");
    REQUIRE_FALSE(a.diags.hadError());

    Lexed b(R"("a\nb\tc\\d\"e\0f\x41")");
    REQUIRE(b.tokens[0].stringValue == "a\nb\tc\\d\"e\0fA"s);
    REQUIRE_FALSE(b.diags.hadError());
}

TEST_CASE("strings pass UTF-8 through unchanged", "[lexer]") {
    Lexed lx("\"h\xC3\xA9llo\""); // "héllo"
    REQUIRE(lx.tokens[0].stringValue == "h\xC3\xA9llo");
    REQUIRE_FALSE(lx.diags.hadError());
}

TEST_CASE("unknown escape recovers", "[lexer]") {
    Lexed lx(R"("\q")");
    REQUIRE(lx.diags.errorCount() == 1);
    REQUIRE(lx.diags.diagnostics()[0].message == "unknown escape sequence '\\q'");
    REQUIRE(lx.tokens[0].stringValue == "q");
}

TEST_CASE("bad hex escape", "[lexer]") {
    Lexed lx(R"("\xZZ")");
    REQUIRE(lx.diags.errorCount() == 1);
    REQUIRE(lx.diags.diagnostics()[0].message == "\\x escape requires two hex digits");
}

TEST_CASE("unterminated string has a precise location", "[lexer]") {
    Lexed lx("x := 1\ny := \"abc\nz := 2\n");
    REQUIRE(lx.diags.errorCount() == 1);
    const Diagnostic& d = lx.diags.diagnostics()[0];
    REQUIRE(d.message == "unterminated string literal");
    REQUIRE(lx.sm.lineCol(d.span.file, d.span.begin) == LineCol{2, 6});

    // The rendered form carries file:line:col (Phase 1 DoD: located error).
    std::string rendered = lx.diags.render(d);
    REQUIRE(rendered.find("error[E0002]: unterminated string literal\n  --> test.anv:2:6\n") == 0);

    // Lexing recovers: the z-line still produces sane tokens.
    auto ks = lx.kinds();
    REQUIRE(std::count(ks.begin(), ks.end(), K::Identifier) == 3);
}

// ---------------------------------------------------------------------------
// Character literals
// ---------------------------------------------------------------------------

TEST_CASE("character literal values", "[lexer]") {
    const std::pair<const char*, uint64_t> table[] = {
        {"'a'", 97}, {"'\\n'", 10}, {"'\\x41'", 65}, {"'\\''", 39}, {"'\\\\'", 92}, {"'0'", 48},
    };
    for (auto [text, expected] : table) {
        Lexed lx{text};
        INFO("literal: " << text);
        REQUIRE(lx.tokens[0].kind == K::CharLit);
        REQUIRE(lx.tokens[0].intValue == expected);
        REQUIRE_FALSE(lx.diags.hadError());
    }
}

TEST_CASE("character literal errors", "[lexer]") {
    REQUIRE(Lexed("''").diags.diagnostics()[0].message == "empty character literal");
    REQUIRE(Lexed("'ab'").diags.diagnostics()[0].message ==
            "character literal contains more than one character");
    REQUIRE(Lexed("'\xC3\xA9'").diags.diagnostics()[0].message ==
            "character literal must be a single ASCII character or escape");
    REQUIRE(Lexed("'a").diags.diagnostics()[0].message == "unterminated character literal");
}

// ---------------------------------------------------------------------------
// Comments
// ---------------------------------------------------------------------------

TEST_CASE("comments are skipped", "[lexer]") {
    REQUIRE(kindsOf("# a full-line comment\nx") ==
            std::vector<K>{K::Identifier, K::Terminator, K::Eof});
    REQUIRE(kindsOf("x # trailing, with # inside") ==
            std::vector<K>{K::Identifier, K::Terminator, K::Eof});
}

TEST_CASE("a trailing comment does not suppress the terminator", "[lexer]") {
    REQUIRE(kindsOf("x := 1  # note\ny := 2") ==
            std::vector<K>{K::Identifier, K::ColonEq, K::IntLit, K::Terminator, K::Identifier,
                           K::ColonEq, K::IntLit, K::Terminator, K::Eof});
}

// ---------------------------------------------------------------------------
// Terminator insertion (LANGUAGE_REFERENCE.md §2.3)
// ---------------------------------------------------------------------------

TEST_CASE("newlines terminate statements", "[lexer]") {
    REQUIRE(kindsOf("x := 1\ny := 2\n") ==
            std::vector<K>{K::Identifier, K::ColonEq, K::IntLit, K::Terminator, K::Identifier,
                           K::ColonEq, K::IntLit, K::Terminator, K::Eof});
}

TEST_CASE("end of file terminates a trailing statement", "[lexer]") {
    REQUIRE(kindsOf("x := 1") ==
            std::vector<K>{K::Identifier, K::ColonEq, K::IntLit, K::Terminator, K::Eof});
}

TEST_CASE("operators and commas continue across lines", "[lexer]") {
    REQUIRE(kindsOf("a +\n b") ==
            std::vector<K>{K::Identifier, K::Plus, K::Identifier, K::Terminator, K::Eof});
    REQUIRE(kindsOf("f(1,\n2)") == std::vector<K>{K::Identifier, K::LParen, K::IntLit, K::Comma,
                                                  K::IntLit, K::RParen, K::Terminator, K::Eof});
    REQUIRE(kindsOf("x :=\n 5") ==
            std::vector<K>{K::Identifier, K::ColonEq, K::IntLit, K::Terminator, K::Eof});
}

TEST_CASE("blank lines produce a single terminator", "[lexer]") {
    REQUIRE(kindsOf("x\n\n\ny") == std::vector<K>{K::Identifier, K::Terminator, K::Identifier,
                                                  K::Terminator, K::Eof});
}

TEST_CASE("semicolon is an explicit terminator", "[lexer]") {
    REQUIRE(kindsOf("x := 1; y := 2") ==
            std::vector<K>{K::Identifier, K::ColonEq, K::IntLit, K::Terminator, K::Identifier,
                           K::ColonEq, K::IntLit, K::Terminator, K::Eof});
    // No doubled terminator when a newline follows the semicolon.
    REQUIRE(kindsOf("x := 1;\ny := 2") ==
            std::vector<K>{K::Identifier, K::ColonEq, K::IntLit, K::Terminator, K::Identifier,
                           K::ColonEq, K::IntLit, K::Terminator, K::Eof});
}

TEST_CASE("braces interact correctly with terminators", "[lexer]") {
    REQUIRE(kindsOf("{\nx") == std::vector<K>{K::LBrace, K::Identifier, K::Terminator, K::Eof});
    REQUIRE(kindsOf("}\nx") == std::vector<K>{K::RBrace, K::Terminator, K::Identifier,
                                              K::Terminator, K::Eof});
}

TEST_CASE("type keywords end statements", "[lexer]") {
    REQUIRE(kindsOf("x: i32\ny: bool") ==
            std::vector<K>{K::Identifier, K::Colon, K::KwI32, K::Terminator, K::Identifier,
                           K::Colon, K::KwBool, K::Terminator, K::Eof});
}

// ---------------------------------------------------------------------------
// Spans and invalid characters
// ---------------------------------------------------------------------------

TEST_CASE("token spans are exact byte ranges", "[lexer]") {
    Lexed lx("ab := 3");
    REQUIRE(lx.tokens[0].span == Span{lx.file, 0, 2});
    REQUIRE(lx.tokens[1].span == Span{lx.file, 3, 5});
    REQUIRE(lx.tokens[2].span == Span{lx.file, 6, 7});
    REQUIRE(lx.sm.text(lx.tokens[0].span) == "ab");
}

TEST_CASE("invalid characters are reported and skipped", "[lexer]") {
    Lexed lx("x @ y");
    REQUIRE(lx.diags.errorCount() == 1);
    REQUIRE(lx.diags.diagnostics()[0].message == "unexpected character '@'");
    REQUIRE(lx.diags.diagnostics()[0].span == Span{lx.file, 2, 3});
    REQUIRE(lx.kinds() ==
            std::vector<K>{K::Identifier, K::Identifier, K::Terminator, K::Eof});
}

TEST_CASE("a multi-byte invalid character yields one diagnostic", "[lexer]") {
    Lexed lx("x \xC3\xA9 y"); // é outside a string
    REQUIRE(lx.diags.errorCount() == 1);
    REQUIRE(lx.diags.diagnostics()[0].message == "invalid character in source");
    REQUIRE(lx.diags.diagnostics()[0].span.length() == 2);
}

TEST_CASE("comment styles from other languages are named and skipped", "[lexer]") {
    Lexed line("x := 1 // don't lex this\ny := 2\n");
    REQUIRE(line.diags.errorCount() == 1);
    REQUIRE(line.diags.diagnostics()[0].message == "'//' does not start a comment");

    Lexed block("/* it's\ntwo lines */ y := 2\n");
    REQUIRE(block.diags.errorCount() == 1);
    REQUIRE(block.diags.diagnostics()[0].message == "'/*' does not start a comment");
    auto ks = block.kinds();
    REQUIRE(std::count(ks.begin(), ks.end(), K::Identifier) == 1); // y survives

    // Division is untouched.
    REQUIRE_FALSE(Lexed("x := a / b\nx /= 2\n").diags.hadError());
}
