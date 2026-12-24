#include <catch2/catch_test_macros.hpp>

#include "user/editor/commands.h"

#include <string>

using namespace FeatherOS::Editor;

TEST_CASE("commands: a new line keeps the indent and opens one after a bracket",
          "[editor][commands]")
{
    CHECK(NextLineIndent("    int x;", Language::C, 4, true) == "    ");
    CHECK(NextLineIndent("    if (a) {", Language::C, 4, true) == "        ");
    CHECK(NextLineIndent("\tfoo(", Language::Cpp, 4, false) == "\t\t");
    CHECK(NextLineIndent("def f():", Language::Python, 4, true) == "    ");
    CHECK(NextLineIndent("if x; then", Language::Shell, 2, true) == "  ");
    CHECK(NextLineIndent("all: dep", Language::Make, 4, false).empty());
    CHECK(NextLineIndent("", Language::C, 4, true).empty());
}

TEST_CASE("commands: line comment toggles on and off", "[editor][commands]")
{
    Document document;
    document.Load("int a;\n    int b;\n\nint c;\n");
    LineEdit edit = ToggleLineComment(document, 0, 3, Language::C);
    CHECK(edit.changed);
    CHECK(document.Text() == "// int a;\n//     int b;\n\n// int c;\n");
    edit = ToggleLineComment(document, 0, 3, Language::C);
    CHECK(edit.changed);
    CHECK(document.Text() == "int a;\n    int b;\n\nint c;\n");
    document.Undo();
    CHECK(document.Text() == "// int a;\n//     int b;\n\n// int c;\n");
    document.Undo();
    CHECK(document.Text() == "int a;\n    int b;\n\nint c;\n");
}

TEST_CASE("commands: one uncommented line makes the toggle comment all", "[editor][commands]")
{
    Document document;
    document.Load("# a\nb\n");
    ToggleLineComment(document, 0, 1, Language::Shell);
    CHECK(document.Text() == "# # a\n# b\n");
}

TEST_CASE("commands: a language without a line comment does nothing", "[editor][commands]")
{
    Document document;
    document.Load("{}");
    CHECK_FALSE(ToggleLineComment(document, 0, 0, Language::Json).changed);
    CHECK(document.Text() == "{}");
}

TEST_CASE("commands: indent and outdent lines", "[editor][commands]")
{
    Document document;
    document.Load("a\n\n  b\n\tc\n");
    CHECK(IndentLines(document, 0, 3, 4, true).changed);
    CHECK(document.Text() == "    a\n\n      b\n    \tc\n");
    CHECK(OutdentLines(document, 0, 3, 4).changed);
    CHECK(document.Text() == "a\n\n  b\n\tc\n");
    CHECK(OutdentLines(document, 2, 3, 4).changed);
    CHECK(document.Text() == "a\n\nb\nc\n");
    CHECK_FALSE(OutdentLines(document, 0, 3, 4).changed);
}

TEST_CASE("commands: brackets match across lines and nesting", "[editor][commands]")
{
    Document document;
    document.Load("f(a[1], (b))\n{\n  x;\n}\n");
    auto pair = MatchBracket(document, 1);
    REQUIRE(pair);
    CHECK(pair->near == 1);
    CHECK(pair->far == 11);
    pair = MatchBracket(document, 12);
    REQUIRE(pair);
    CHECK(pair->near == 11);
    CHECK(pair->far == 1);
    pair = MatchBracket(document, 13);
    REQUIRE(pair);
    CHECK(pair->far == document.Text().rfind('}'));
    CHECK_FALSE(MatchBracket(document, 0));
    Document open;
    open.Load("(((");
    CHECK_FALSE(MatchBracket(open, 0));
}

TEST_CASE("commands: word moves stay in one line", "[editor][commands]")
{
    const std::string line = "foo_bar  += baz(1)";
    CHECK(WordStart(line, 5) == 0);
    CHECK(WordEnd(line, 5) == 7);
    CHECK(NextWord(line, 0) == 7);
    CHECK(NextWord(line, 7) == 11);
    CHECK(NextWord(line, 11) == 15);
    CHECK(PreviousWord(line, 11) == 9);
    CHECK(PreviousWord(line, 9) == 0);
    CHECK(PreviousWord(line, 0) == 0);
    CHECK(NextWord(line, line.size()) == line.size());
}
