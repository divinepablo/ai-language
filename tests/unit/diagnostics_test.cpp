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

    diags.error(Span{f, 0, 1}, "an error");
    REQUIRE(diags.hadError());
    REQUIRE(diags.errorCount() == 1);
    REQUIRE(diags.diagnostics().size() == 2);
}

TEST_CASE("Diagnostic rendering with caret", "[diagnostics]") {
    SourceManager sm;
    FileID f = sm.addFile("test.anv", "x := 1\n");
    DiagnosticEngine diags(sm);

    diags.error(Span{f, 5, 6}, "boom");
    REQUIRE(diags.render(diags.diagnostics()[0]) == "test.anv:1:6: error: boom\n"
                                                    "    x := 1\n"
                                                    "         ^\n");

    diags.error(Span{f, 0, 4}, "wide");
    REQUIRE(diags.render(diags.diagnostics()[1]) == "test.anv:1:1: error: wide\n"
                                                    "    x := 1\n"
                                                    "    ^~~~\n");
}

TEST_CASE("Diagnostic rendering without location", "[diagnostics]") {
    SourceManager sm;
    DiagnosticEngine diags(sm);
    diags.error(Span{}, "cannot open file 'missing.anv'");
    REQUIRE(diags.render(diags.diagnostics()[0]) == "error: cannot open file 'missing.anv'\n");
}

TEST_CASE("Notes render beneath their diagnostic", "[diagnostics]") {
    SourceManager sm;
    FileID f = sm.addFile("test.anv", "x := 1\nx := 2\n");
    DiagnosticEngine diags(sm);

    diags.error(Span{f, 7, 8}, "redeclaration of 'x'")
        .note(Span{f, 0, 1}, "previous declaration of 'x' here");

    REQUIRE(diags.diagnostics().size() == 1); // a note is not its own diagnostic
    REQUIRE(diags.errorCount() == 1);
    REQUIRE(diags.render(diags.diagnostics()[0]) == "test.anv:2:1: error: redeclaration of 'x'\n"
                                                    "    x := 2\n"
                                                    "    ^\n"
                                                    "test.anv:1:1: note: previous declaration "
                                                    "of 'x' here\n"
                                                    "    x := 1\n"
                                                    "    ^\n");
}

TEST_CASE("renderAll ends with an error summary", "[diagnostics]") {
    SourceManager sm;
    FileID f = sm.addFile("test.anv", "x\n");
    DiagnosticEngine clean(sm);
    REQUIRE(clean.renderAll().empty()); // nothing reported, nothing summarized

    DiagnosticEngine one(sm);
    one.error(Span{f, 0, 1}, "boom");
    REQUIRE(one.renderAll().find("1 error generated.\n") != std::string::npos);

    DiagnosticEngine several(sm);
    several.error(Span{f, 0, 1}, "boom");
    several.warning(Span{f, 0, 1}, "hmm"); // warnings do not count
    several.error(Span{f, 0, 1}, "bang");
    std::string rendered = several.renderAll();
    REQUIRE(rendered.find("2 errors generated.\n") != std::string::npos);
}
