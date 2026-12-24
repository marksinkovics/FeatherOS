#include <catch2/catch_test_macros.hpp>

#include "user/editor/lexer.h"

#include <initializer_list>
#include <string>
#include <vector>

using namespace FeatherOS::Editor;

namespace
{

const char* Name(Token token)
{
    switch (token)
    {
    case Token::Plain:
        return "Plain";
    case Token::Keyword:
        return "Keyword";
    case Token::Type:
        return "Type";
    case Token::Function:
        return "Function";
    case Token::String:
        return "String";
    case Token::Number:
        return "Number";
    case Token::Comment:
        return "Comment";
    case Token::Preprocessor:
        return "Preprocessor";
    case Token::Variable:
        return "Variable";
    case Token::Attribute:
        return "Attribute";
    case Token::Heading:
        return "Heading";
    case Token::Code:
        return "Code";
    case Token::Operator:
        return "Operator";
    case Token::Property:
        return "Property";
    case Token::Link:
        return "Link";
    }
    return "?";
}

using Golden = std::vector<std::string>;

// "Token:text" for each span of a line.
Golden Spans(Language language, const std::string& line, LexState* state)
{
    std::vector<Span> spans;
    *state = Lex(language, line, *state, spans);
    Golden out;
    size_t last = 0;
    for (const Span& span : spans)
    {
        REQUIRE(span.begin >= last);
        REQUIRE(span.end > span.begin);
        REQUIRE(span.end <= line.size());
        last = span.end;
        out.push_back(std::string(Name(span.token)) + ":" +
                      line.substr(span.begin, span.end - span.begin));
    }
    return out;
}

Golden One(Language language, const std::string& line)
{
    LexState state;
    return Spans(language, line, &state);
}

struct Lines
{
    Language language;
    LexState state;

    Golden Next(const std::string& line)
    {
        return Spans(language, line, &state);
    }
};

} // namespace

TEST_CASE("lexer: C keywords, types, numbers, strings", "[editor][lexer]")
{
    CHECK(One(Language::C, "static int x = 0x1F + 3.5e-2f;") ==
          Golden{"Keyword:static", "Type:int", "Number:0x1F", "Number:3.5e-2f"});
    CHECK(One(Language::C, "char* s = \"a\\\"b\"; char c = '\\'';") ==
          Golden{"Type:char", "String:\"a\\\"b\"", "Type:char", "String:'\\''"});
    CHECK(One(Language::C, "x = 1; // note") == Golden{"Number:1", "Comment:// note"});
    CHECK(One(Language::C, "class Foo") == Golden{});
}

TEST_CASE("lexer: C preprocessor", "[editor][lexer]")
{
    CHECK(One(Language::C, "#include <stdio.h>") ==
          Golden{"Preprocessor:#include", "String:<stdio.h>"});
    CHECK(One(Language::Cpp, "  #  define N 10") == Golden{"Preprocessor:#  define", "Number:10"});
    CHECK(One(Language::C, "#include \"a.h\"") ==
          Golden{"Preprocessor:#include", "String:\"a.h\""});
}

TEST_CASE("lexer: C block comment carries across lines", "[editor][lexer]")
{
    Lines lines{Language::C, {}};
    CHECK(lines.Next("int a; /* start") == Golden{"Type:int", "Comment:/* start"});
    CHECK(lines.state.kind != 0);
    CHECK(lines.Next("middle return") == Golden{"Comment:middle return"});
    CHECK(lines.Next("end */ return 1;") == Golden{"Comment:end */", "Keyword:return", "Number:1"});
    CHECK(lines.state.kind == 0);
    CHECK(lines.Next("/* one */ int") == Golden{"Comment:/* one */", "Type:int"});
}

TEST_CASE("lexer: C++ keywords, digit separators, raw strings", "[editor][lexer]")
{
    CHECK(One(Language::Cpp, "constexpr auto n = 1'000'000;") ==
          Golden{"Keyword:constexpr", "Keyword:auto", "Number:1'000'000"});
    CHECK(One(Language::Cpp, "template <typename T> class A;") ==
          Golden{"Keyword:template", "Keyword:typename", "Keyword:class"});
    Lines lines{Language::Cpp, {}};
    CHECK(lines.Next("auto s = R\"x(first ) \"") ==
          Golden{"Keyword:auto", "String:R\"x(first ) \""});
    CHECK(lines.state.kind != 0);
    CHECK(lines.Next("still // not a comment )\" ") ==
          Golden{"String:still // not a comment )\" "});
    CHECK(lines.Next("end)x\"; int y;") == Golden{"String:end)x\"", "Type:int"});
    CHECK(lines.state.kind == 0);
    CHECK(One(Language::Cpp, "R\"(a)\" 1") == Golden{"String:R\"(a)\"", "Number:1"});
}

TEST_CASE("lexer: Swift", "[editor][lexer]")
{
    CHECK(One(Language::Swift, "@main struct App: Codable { let n: Int = 0b101 }") ==
          Golden{"Attribute:@main", "Keyword:struct", "Type:App", "Type:Codable", "Keyword:let",
                 "Type:Int", "Number:0b101"});
    CHECK(One(Language::Swift, "#if os(Linux) // x") ==
          Golden{"Preprocessor:#if", "Type:Linux", "Comment:// x"});
    CHECK(One(Language::Swift, "let s = \"a\\(b)\" + #\"raw \\n\"#") ==
          Golden{"Keyword:let", "String:\"a\\(b)\"", "String:#\"raw \\n\"#"});
}

TEST_CASE("lexer: Swift nested comments and multi-line strings carry", "[editor][lexer]")
{
    Lines lines{Language::Swift, {}};
    CHECK(lines.Next("a /* one /* two") == Golden{"Comment:/* one /* two"});
    CHECK(lines.Next("*/ still comment") == Golden{"Comment:*/ still comment"});
    CHECK(lines.Next("*/ func") == Golden{"Comment:*/", "Keyword:func"});
    CHECK(lines.state.kind == 0);
    CHECK(lines.Next("let t = \"\"\"") == Golden{"Keyword:let", "String:\"\"\""});
    CHECK(lines.Next("  let inside = \"x\"") == Golden{"String:  let inside = \"x\""});
    CHECK(lines.Next("  \"\"\" + x") == Golden{"String:  \"\"\""});
    CHECK(lines.state.kind == 0);
    CHECK(One(Language::Swift, "let u = \"\"\"a\"\"\" // c") ==
          Golden{"Keyword:let", "String:\"\"\"a\"\"\"", "Comment:// c"});
}

TEST_CASE("lexer: shell", "[editor][lexer]")
{
    CHECK(One(Language::Shell, "if [ \"$A\" = x ]; then echo ${B:-1} # done") ==
          Golden{"Keyword:if", "String:\"$A\"", "Keyword:then", "Variable:${B:-1}",
                 "Comment:# done"});
    CHECK(One(Language::Shell, "FOO=bar make $@ 2>&1") == Golden{"Variable:FOO", "Variable:$@"});
    CHECK(One(Language::Shell, "echo a#b 'it''s'") == Golden{"String:'it'", "String:'s'"});
}

TEST_CASE("lexer: shell heredocs and quotes carry", "[editor][lexer]")
{
    Lines lines{Language::Shell, {}};
    CHECK(lines.Next("cat <<'EOF' > out") == Golden{});
    CHECK(lines.state.kind != 0);
    CHECK(lines.Next("if $x then") == Golden{"String:if $x then"});
    CHECK(lines.Next("") == Golden{});
    CHECK(lines.Next("EOF") == Golden{"Keyword:EOF"});
    CHECK(lines.state.kind == 0);
    CHECK(lines.Next("done") == Golden{"Keyword:done"});

    CHECK(lines.Next("cat <<-END") == Golden{});
    CHECK(lines.Next("\tbody") == Golden{"String:\tbody"});
    CHECK(lines.Next("\tEND") == Golden{"Keyword:\tEND"});
    CHECK(lines.state.kind == 0);

    CHECK(lines.Next("echo \"a") == Golden{"String:\"a"});
    CHECK(lines.Next("b $c\" ok") == Golden{"String:b $c\""});
    CHECK(lines.state.kind == 0);
    CHECK(lines.Next("echo 'x") == Golden{"String:'x"});
    CHECK(lines.Next("y\\' fi") == Golden{"String:y\\'", "Keyword:fi"});
}

TEST_CASE("lexer: CMake", "[editor][lexer]")
{
    CHECK(One(Language::CMake, "add_executable(app ${SRCS} \"a b\") # c") ==
          Golden{"Function:add_executable", "Variable:${SRCS}", "String:\"a b\"", "Comment:# c"});
    CHECK(One(Language::CMake, "IF(WIN32)") == Golden{"Keyword:IF", "Type:WIN32"});
    CHECK(One(Language::CMake, "target_link_libraries(a PRIVATE b $<TARGET_FILE:c>)") ==
          Golden{"Function:target_link_libraries", "Type:PRIVATE", "Variable:$<TARGET_FILE:c>"});
}

TEST_CASE("lexer: CMake brackets and quoted arguments carry", "[editor][lexer]")
{
    Lines lines{Language::CMake, {}};
    CHECK(lines.Next("#[==[ block") == Golden{"Comment:#[==[ block"});
    CHECK(lines.Next("]] still ]=]") == Golden{"Comment:]] still ]=]"});
    CHECK(lines.Next("end ]==] set(x)") == Golden{"Comment:end ]==]", "Function:set"});
    CHECK(lines.state.kind == 0);
    CHECK(lines.Next("message(\"a") == Golden{"Function:message", "String:\"a"});
    CHECK(lines.Next("b\\\" c\") ") == Golden{"String:b\\\" c\""});
    CHECK(lines.Next("set(x [[raw") == Golden{"Function:set", "String:[[raw"});
    CHECK(lines.Next("more]] y)") == Golden{"String:more]]"});
    CHECK(lines.state.kind == 0);
}

TEST_CASE("lexer: Make", "[editor][lexer]")
{
    CHECK(One(Language::Make, "CC := clang # tool") == Golden{"Variable:CC", "Comment:# tool"});
    CHECK(One(Language::Make, "CFLAGS += -O2 $(INC)") ==
          Golden{"Variable:CFLAGS", "Variable:$(INC)"});
    CHECK(One(Language::Make, "all: main.o $(OBJS)") == Golden{"Function:all", "Variable:$(OBJS)"});
    CHECK(One(Language::Make, "\t@$(CC) -o $@ $^") ==
          Golden{"Operator:@", "Variable:$(CC)", "Variable:$@", "Variable:$^"});
    CHECK(One(Language::Make, "ifeq ($(A),b)") == Golden{"Keyword:ifeq", "Variable:$(A)"});
    CHECK(One(Language::Make, "# hello") == Golden{"Comment:# hello"});
    CHECK(One(Language::Make, "include foo.mk") == Golden{"Keyword:include"});
}

TEST_CASE("lexer: Markdown", "[editor][lexer]")
{
    CHECK(One(Language::Markdown, "## Title") == Golden{"Heading:## Title"});
    CHECK(One(Language::Markdown, "#hashtag") == Golden{});
    CHECK(One(Language::Markdown, "- item with `code` and [link](http://x)") ==
          Golden{"Operator:-", "Code:`code`", "Link:[link](http://x)"});
    CHECK(One(Language::Markdown, "12. step") == Golden{"Operator:12."});
    CHECK(One(Language::Markdown, "> quoted") == Golden{"Comment:> quoted"});
}

TEST_CASE("lexer: Markdown fences carry", "[editor][lexer]")
{
    Lines lines{Language::Markdown, {}};
    CHECK(lines.Next("```cpp") == Golden{"Code:```cpp"});
    CHECK(lines.Next("# not a heading") == Golden{"Code:# not a heading"});
    CHECK(lines.Next("~~~") == Golden{"Code:~~~"});
    CHECK(lines.state.kind != 0);
    CHECK(lines.Next("```") == Golden{"Code:```"});
    CHECK(lines.state.kind == 0);
    CHECK(lines.Next("# back") == Golden{"Heading:# back"});
    CHECK(lines.Next("````") == Golden{"Code:````"});
    CHECK(lines.Next("```") == Golden{"Code:```"});
    CHECK(lines.state.kind != 0);
    CHECK(lines.Next("````") == Golden{"Code:````"});
    CHECK(lines.state.kind == 0);
}

TEST_CASE("lexer: JSON", "[editor][lexer]")
{
    CHECK(One(Language::Json, "  \"name\": \"a\\\"b\", \"n\": -1.5e3, \"ok\": true, \"x\": null") ==
          Golden{"Property:\"name\"", "String:\"a\\\"b\"", "Property:\"n\"", "Number:-1.5e3",
                 "Property:\"ok\"", "Keyword:true", "Property:\"x\"", "Keyword:null"});
    CHECK(One(Language::Json, "[1, 2]") == Golden{"Number:1", "Number:2"});
}

TEST_CASE("lexer: plain languages give no spans and keep the start state", "[editor][lexer]")
{
    for (Language language :
         {Language::Plain, Language::Python, Language::Ninja, Language::Toml, Language::Diff})
    {
        LexState state;
        CHECK(Spans(language, "def x(): # y \"z\"", &state).empty());
        CHECK(state.kind == 0);
    }
}

TEST_CASE("lexer: states compare and re-lexing stops when they agree", "[editor][lexer]")
{
    LexState a;
    LexState b;
    CHECK(a == b);
    std::vector<Span> spans;
    const LexState open = Lex(Language::Cpp, "R\"ab(x", a, spans);
    CHECK_FALSE(open == a);
    const LexState again = Lex(Language::Cpp, "R\"ab(x", a, spans);
    CHECK(open == again);
    const LexState other = Lex(Language::Cpp, "R\"ac(x", a, spans);
    CHECK_FALSE(open == other);
}

TEST_CASE("lexer: spans cover only inside the line for any input", "[editor][lexer]")
{
    const char* samples[] = {
        "\"unterminated", "'",  "/*", "R\"", "R\"(", "$",   "${",   "$(",  "#[=",    "[=[", "`",
        "[a](",           "\\", "0x", "1e+", "<<",   "<<-", "<<''", "#\"", "\"\"\"", ""};
    for (Language language : {Language::C, Language::Cpp, Language::Swift, Language::CMake,
                              Language::Make, Language::Shell, Language::Markdown, Language::Json})
    {
        for (const char* sample : samples)
        {
            LexState state;
            Spans(language, sample, &state);
            Spans(language, sample, &state);
        }
    }
}

TEST_CASE("lexer: language by path", "[editor][lexer]")
{
    CHECK(LanguageForPath("/src/a.c") == Language::C);
    CHECK(LanguageForPath("/src/a.cpp") == Language::Cpp);
    CHECK(LanguageForPath("x.h") == Language::Cpp);
    CHECK(LanguageForPath("/p/CMakeLists.txt") == Language::CMake);
    CHECK(LanguageForPath("toolchain.cmake") == Language::CMake);
    CHECK(LanguageForPath("/p/Makefile") == Language::Make);
    CHECK(LanguageForPath("rules.mk") == Language::Make);
    CHECK(LanguageForPath("build.ninja") == Language::Ninja);
    CHECK(LanguageForPath("a.swift") == Language::Swift);
    CHECK(LanguageForPath("run.sh") == Language::Shell);
    CHECK(LanguageForPath("README.md") == Language::Markdown);
    CHECK(LanguageForPath("a.json") == Language::Json);
    CHECK(LanguageForPath("notes.txt") == Language::Plain);
    CHECK(LanguageForPath("") == Language::Plain);
    CHECK(std::string(LanguageName(Language::Cpp)) == "C++");
}
