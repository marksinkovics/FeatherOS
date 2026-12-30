#include <catch2/catch_test_macros.hpp>

#include "user/swiftdiag/swift_tokens.h"

#include <string>
#include <vector>

using namespace FeatherOS::SwiftDiag;

namespace
{

std::vector<std::string> Words(const std::string& source)
{
    std::vector<std::string> words;
    for (const Token& token : Tokenize(source))
    {
        words.emplace_back(token.text);
    }
    return words;
}

} // namespace

TEST_CASE("swift tokens: comments are dropped, nested block comments too", "[swiftdiag]")
{
    const std::string source = "let a = 1 // func hidden()\n/* outer /* inner */ still */ let b";
    CHECK(Words(source) == std::vector<std::string>{"let", "a", "=", "1", "let", "b"});
}

TEST_CASE("swift tokens: positions are 1-based bytes", "[swiftdiag]")
{
    const std::string source = "let a = 1\n  func f()\n";
    const std::vector<Token> tokens = Tokenize(source);
    REQUIRE(tokens.size() == 8);
    CHECK(tokens[0].line == 1);
    CHECK(tokens[0].column == 1);
    CHECK(tokens[1].column == 5);
    CHECK(tokens[4].text == "func");
    CHECK(tokens[4].line == 2);
    CHECK(tokens[4].column == 3);
    CHECK(tokens[4].newlineBefore);
    CHECK(!tokens[3].newlineBefore);
}

TEST_CASE("swift tokens: a string hides what looks like code", "[swiftdiag]")
{
    const std::string source = "let s = \"func fake() { // not a comment\"\nlet t = 2";
    const std::vector<Token> tokens = Tokenize(source);
    REQUIRE(tokens.size() == 8);
    CHECK(tokens[3].kind == TokenKind::String);
    CHECK(tokens[3].text == "\"func fake() { // not a comment\"");
    CHECK(tokens[4].text == "let");
    CHECK(tokens[4].line == 2);
}

TEST_CASE("swift tokens: interpolation yields tokens, escapes do not", "[swiftdiag]")
{
    const std::string source = "let s = \"a \\(name + \"x\\(inner)\") b \\\" c\"; let z";
    const std::vector<Token> tokens = Tokenize(source);
    std::vector<std::string> identifiers;
    for (const Token& token : tokens)
    {
        if (token.kind == TokenKind::Identifier)
        {
            identifiers.emplace_back(token.text);
        }
    }
    CHECK(identifiers == std::vector<std::string>{"s", "name", "inner", "z"});
    CHECK(tokens.back().text == "z");
}

TEST_CASE("swift tokens: raw and multi-line strings", "[swiftdiag]")
{
    const std::string raw = "let r = #\"a \"quote\" \\(not interpolated) \\#(interp)\"#\nlet q";
    const std::vector<Token> tokens = Tokenize(raw);
    std::vector<std::string> identifiers;
    for (const Token& token : tokens)
    {
        if (token.kind == TokenKind::Identifier)
        {
            identifiers.emplace_back(token.text);
        }
    }
    CHECK(identifiers == std::vector<std::string>{"r", "interp", "q"});

    const std::string multi =
        "let m = \"\"\"\n  func hidden() {\n  \"quoted\"\n  \"\"\"\nlet after";
    const std::vector<Token> tokens2 = Tokenize(multi);
    REQUIRE(tokens2.size() == 6);
    CHECK(tokens2[3].kind == TokenKind::String);
    CHECK(tokens2[4].text == "let");
    CHECK(tokens2[4].line == 5);
    CHECK(tokens2[5].text == "after");
}

TEST_CASE("swift tokens: attributes, directives, operators and backticks", "[swiftdiag]")
{
    const std::vector<Token> tokens = Tokenize("@State var `class` = 1 ?? 2 #if DEBUG\n$0 ->");
    REQUIRE(tokens.size() == 11);
    CHECK(tokens[0].kind == TokenKind::Attribute);
    CHECK(tokens[0].text == "@State");
    CHECK(tokens[2].kind == TokenKind::Identifier);
    CHECK(IdentifierName(tokens[2]) == "class");
    CHECK(tokens[5].kind == TokenKind::Operator);
    CHECK(tokens[5].text == "??");
    CHECK(tokens[7].kind == TokenKind::Directive);
    CHECK(tokens[9].text == "$0");
    CHECK(tokens[10].text == "->");
}

TEST_CASE("swift tokens: numbers keep their suffixes and exponents", "[swiftdiag]")
{
    CHECK(Words("0xFF_u 1.5e-3 1_000 2.0") ==
          std::vector<std::string>{"0xFF_u", "1.5e-3", "1_000", "2.0"});
}

TEST_CASE("swift tokens: unterminated input does not hang", "[swiftdiag]")
{
    CHECK(!Tokenize("let s = \"abc").empty());
    CHECK_NOTHROW(Tokenize("/* never closed"));
    CHECK(Tokenize("\"\\(").size() >= 1);
    CHECK(Tokenize("").empty());
}
