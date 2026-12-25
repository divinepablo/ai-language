#include "catch_amalgamated.hpp"

#include "anvil/diagnostics/diagnostics.hpp"
#include "anvil/diagnostics/source_manager.hpp"

using namespace anvil;

TEST_CASE("SourceManager registers files and serves text", "[diagnostics]") {
    SourceManager sm;
    FileID f = sm.addFile("a.anv", "hello\nworld\n");
    REQUIRE(f.isValid());
    REQUIRE(sm.fileName(f) == "a.anv");
    REQUIRE(sm.contents(f) == "hello\nworld\n");
    REQUIRE(sm.text(Span{f, 6, 11}) == "world");
}

TEST_CASE("SourceManager line/column mapping", "[diagnostics]") {
    SourceManager sm;
    FileID f = sm.addFile("a.anv", "a\nbc\n");

    REQUIRE(sm.lineCol(f, 0) == LineCol{1, 1}); // 'a'
    REQUIRE(sm.lineCol(f, 1) == LineCol{1, 2}); // the newline itself
    REQUIRE(sm.lineCol(f, 2) == LineCol{2, 1}); // 'b'
    REQUIRE(sm.lineCol(f, 3) == LineCol{2, 2}); // 'c'
    REQUIRE(sm.lineCol(f, 5) == LineCol{3, 1}); // end of file

    REQUIRE(sm.lineText(f, 1) == "a");
    REQUIRE(sm.lineText(f, 2) == "bc");
    REQUIRE(sm.lineText(f, 3) == "");
}

TEST_CASE("SourceManager handles CRLF lines", "[diagnostics]") {
    SourceManager sm;
    FileID f = sm.addFile("a.anv", "ab\r\ncd");
    REQUIRE(sm.lineText(f, 1) == "ab"); // \r stripped
    REQUIRE(sm.lineText(f, 2) == "cd");
    REQUIRE(sm.lineCol(f, 4) == LineCol{2, 1});
}

TEST_CASE("SourceManager missing file from disk", "[diagnostics]") {
    SourceManager sm;
    REQUIRE_FALSE(sm.addFileFromDisk("definitely/not/a/real/path.anv").has_value());
}

TEST_CASE("DiagnosticEngine counts errors", "[diagnostics]") {
    SourceManager sm;
    FileID f = sm.addFile("a.anv", "x\n");
    DiagnosticEngine diags(sm);
    REQUIRE_FALSE(diags.hadError());

    diags.warning(Span{f, 0, 1}, "just a warning");
    REQUIRE_FALSE(diags.hadError());

    diags.error(DiagCode::UnexpectedToken, Span{f, 0, 1}, "an error");
    REQUIRE(diags.hadError());
    REQUIRE(diags.errorCount() == 1);
    REQUIRE(diags.diagnostics().size() == 2);
}

TEST_CASE("Diagnostic rendering with caret", "[diagnostics]") {
    SourceManager sm;
    FileID f = sm.addFile("test.anv", "x := 1\n");
    DiagnosticEngine diags(sm);

    diags.error(DiagCode::UnexpectedToken, Span{f, 5, 6}, "boom");
    REQUIRE(diags.render(diags.diagnostics()[0]) == "error[E0100]: boom\n"
                                                    "  --> test.anv:1:6\n"
                                                    "   |\n"
                                                    " 1 | x := 1\n"
                                                    "   |      ^\n");

    diags.error(DiagCode::UnexpectedToken, Span{f, 0, 4}, "wide").help("make it narrow").help("");
    REQUIRE(diags.render(diags.diagnostics()[1]) == "error[E0100]: wide\n"
                                                    "  --> test.anv:1:1\n"
                                                    "   |\n"
                                                    " 1 | x := 1\n"
                                                    "   | ^~~~\n"
                                                    "   = help: make it narrow\n");
}

TEST_CASE("Carets line up after tabs and non-ASCII text", "[diagnostics]") {
    SourceManager sm;
    FileID f = sm.addFile("test.anv", "\tf(\"\xC3\xA9\xC3\xA9\", x)\n");
    DiagnosticEngine diags(sm);
    diags.error(DiagCode::UndeclaredName, Span{f, 11, 12}, "no x");
    std::string rendered = diags.render(diags.diagnostics()[0]);
    REQUIRE(rendered.find("   | \t        ^\n") != std::string::npos);

    // An underline over the string counts characters, not bytes.
    diags.error(DiagCode::UndeclaredName, Span{f, 3, 9}, "string");
    rendered = diags.render(diags.diagnostics()[1]);
    REQUIRE(rendered.find("   | \t  ^~~~\n") != std::string::npos);
}

TEST_CASE("Diagnostic rendering without location", "[diagnostics]") {
    SourceManager sm;
    DiagnosticEngine diags(sm);
    diags.error(DiagCode::CannotOpenFile, Span{}, "cannot open file 'missing.anv'");
    REQUIRE(diags.render(diags.diagnostics()[0]) ==
            "error[E0600]: cannot open file 'missing.anv'\n");
}

TEST_CASE("Notes render beneath their diagnostic", "[diagnostics]") {
    SourceManager sm;
    FileID f = sm.addFile("test.anv", "x := 1\n\n\n\n\n\n\n\n\nx := 2\n");
    DiagnosticEngine diags(sm);

    diags.error(DiagCode::Redeclaration, Span{f, 15, 16}, "redeclaration of 'x'")
        .note(Span{f, 0, 1}, "previous declaration of 'x' here")
        .help("use '='");

    REQUIRE(diags.diagnostics().size() == 1); // a note is not its own diagnostic
    REQUIRE(diags.errorCount() == 1);
    // Both snippets share one margin, wide enough for the longest line number.
    REQUIRE(diags.render(diags.diagnostics()[0]) == "error[E0202]: redeclaration of 'x'\n"
                                                    "   --> test.anv:10:1\n"
                                                    "    |\n"
                                                    " 10 | x := 2\n"
                                                    "    | ^\n"
                                                    "    = help: use '='\n"
                                                    "note: previous declaration of 'x' here\n"
                                                    "   --> test.anv:1:1\n"
                                                    "    |\n"
                                                    "  1 | x := 1\n"
                                                    "    | ^\n");
}

TEST_CASE("Diagnostic codes are looked up by name", "[diagnostics]") {
    REQUIRE(codeName(DiagCode::InvalidNumber) == "E0005");
    REQUIRE(findDiagInfo("E0300") == &diagInfo(DiagCode::TypeMismatch));
    REQUIRE(findDiagInfo("e0300") == &diagInfo(DiagCode::TypeMismatch));
    REQUIRE(findDiagInfo("E9999") == nullptr);
    REQUIRE(findDiagInfo("") == nullptr);
    for (const DiagInfo& info : allDiagInfos()) {
        INFO(codeName(info.code));
        REQUIRE_FALSE(info.title.empty());
        REQUIRE_FALSE(info.explanation.empty());
    }
}

TEST_CASE("renderAll ends with an error summary", "[diagnostics]") {
    SourceManager sm;
    FileID f = sm.addFile("test.anv", "x\n");
    DiagnosticEngine clean(sm);
    REQUIRE(clean.renderAll().empty()); // nothing reported, nothing summarized

    DiagnosticEngine one(sm);
    one.error(DiagCode::UnexpectedToken, Span{f, 0, 1}, "boom");
    REQUIRE(one.renderAll().find("1 error generated.\n") != std::string::npos);

    DiagnosticEngine several(sm);
    several.error(DiagCode::UnexpectedToken, Span{f, 0, 1}, "boom");
    several.warning(Span{f, 0, 1}, "hmm"); // warnings do not count
    several.error(DiagCode::UnexpectedToken, Span{f, 0, 1}, "bang");
    std::string rendered = several.renderAll();
    REQUIRE(rendered.find("2 errors generated.\n") != std::string::npos);
}
