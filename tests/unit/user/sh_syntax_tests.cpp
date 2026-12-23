#include <catch2/catch_test_macros.hpp>

#include "user/sh/syntax.h"

using namespace FeatherOS::User::Sh;

namespace
{

std::shared_ptr<List> MustParse(const std::string& text)
{
    ParseError error;
    std::shared_ptr<List> list = Parse(text, &error);
    INFO(text << " -> " << error.message);
    REQUIRE(list != nullptr);
    return list;
}

std::string Fails(const std::string& text)
{
    ParseError error;
    REQUIRE(Parse(text, &error) == nullptr);
    return error.message;
}

} // namespace

TEST_CASE("sh syntax: a simple command keeps quoted words raw", "[sh][syntax]")
{
    const auto list = MustParse("echo 'a b' \"c d\" e\\ f");
    REQUIRE(list->items.size() == 1);
    const Command& command = *list->items[0].first.commands[0];
    REQUIRE(command.words.size() == 4);
    CHECK(command.words[1] == "'a b'");
    CHECK(command.words[2] == "\"c d\"");
    CHECK(command.words[3] == "e\\ f");
}

TEST_CASE("sh syntax: assignments come before the command", "[sh][syntax]")
{
    const auto list = MustParse("A=1 B=\"x y\" env C=3");
    const Command& command = *list->items[0].first.commands[0];
    REQUIRE(command.assignments.size() == 2);
    CHECK(command.assignments[0].name == "A");
    CHECK(command.assignments[1].value == "\"x y\"");
    REQUIRE(command.words.size() == 2);
    CHECK(command.words[1] == "C=3");
}

TEST_CASE("sh syntax: lists, and-or, pipes and background", "[sh][syntax]")
{
    const auto list = MustParse("a; b && c || d | e &\nf");
    REQUIRE(list->items.size() == 3);
    CHECK(list->items[1].rest.size() == 2);
    CHECK(list->items[1].rest[0].on_success);
    CHECK_FALSE(list->items[1].rest[1].on_success);
    CHECK(list->items[1].rest[1].pipeline.commands.size() == 2);
    CHECK(list->items[1].background);
    CHECK_FALSE(list->items[2].background);
}

TEST_CASE("sh syntax: redirections and descriptor numbers", "[sh][syntax]")
{
    const auto list = MustParse("cmd < in > out 2>&1 >> log 2>err");
    const Command& command = *list->items[0].first.commands[0];
    REQUIRE(command.redirects.size() == 5);
    CHECK(command.redirects[0].op == RedirectOp::Input);
    CHECK(command.redirects[1].op == RedirectOp::Output);
    CHECK(command.redirects[2].op == RedirectOp::DuplicateOutput);
    CHECK(command.redirects[2].descriptor == 2);
    CHECK(command.redirects[2].target == "1");
    CHECK(command.redirects[3].op == RedirectOp::Append);
    CHECK(command.redirects[4].descriptor == 2);
    CHECK(command.words.size() == 1);
}

TEST_CASE("sh syntax: a digit word not before a redirection stays a word", "[sh][syntax]")
{
    const auto list = MustParse("echo 2 > f");
    const Command& command = *list->items[0].first.commands[0];
    REQUIRE(command.words.size() == 2);
    CHECK(command.words[1] == "2");
    CHECK(command.redirects[0].descriptor == 1);
}

TEST_CASE("sh syntax: compound commands", "[sh][syntax]")
{
    const auto list = MustParse("if a; then b; elif c; then d; else e; fi\n"
                                "for x in 1 2 3; do echo $x; done\n"
                                "while true; do break; done\n"
                                "until false; do :; done\n"
                                "case $x in a|b) echo ab;; (c) echo c;; *) echo other;; esac\n"
                                "{ a; b; }\n(c; d)\n");
    REQUIRE(list->items.size() == 7);
    const auto kind = [&](size_t index)
    { return list->items[index].first.commands[0]->kind; };
    CHECK(kind(0) == CommandKind::If);
    CHECK(list->items[0].first.commands[0]->clauses.size() == 2);
    CHECK(list->items[0].first.commands[0]->otherwise != nullptr);
    CHECK(kind(1) == CommandKind::For);
    CHECK(list->items[1].first.commands[0]->words.size() == 3);
    CHECK(kind(2) == CommandKind::While);
    CHECK(list->items[3].first.commands[0]->until);
    const Command& match = *list->items[4].first.commands[0];
    REQUIRE(match.items.size() == 3);
    CHECK(match.items[0].patterns.size() == 2);
    CHECK(kind(5) == CommandKind::Group);
    CHECK(kind(6) == CommandKind::Subshell);
}

TEST_CASE("sh syntax: function definitions", "[sh][syntax]")
{
    const auto list = MustParse("greet() { echo hi; }\ngreet");
    REQUIRE(list->items.size() == 2);
    const Command& definition = *list->items[0].first.commands[0];
    CHECK(definition.kind == CommandKind::Function);
    CHECK(definition.name == "greet");
    CHECK(definition.function_body->kind == CommandKind::Group);
}

TEST_CASE("sh syntax: here-documents are read after the line", "[sh][syntax]")
{
    const auto list = MustParse("cat <<EOF | wc\nline $x\n\tindent\nEOF\necho after\n");
    REQUIRE(list->items.size() == 2);
    const Command& command = *list->items[0].first.commands[0];
    REQUIRE(command.redirects.size() == 1);
    CHECK(command.redirects[0].here->body == "line $x\n\tindent\n");
    CHECK(command.redirects[0].here->expand);

    const auto quoted = MustParse("cat <<'END'\n$x\nEND\n");
    CHECK_FALSE(quoted->items[0].first.commands[0]->redirects[0].here->expand);
    const auto stripped = MustParse("cat <<-END\n\t\tbody\n\tEND\n");
    CHECK(stripped->items[0].first.commands[0]->redirects[0].here->body == "body\n");
}

TEST_CASE("sh syntax: comments and continuations", "[sh][syntax]")
{
    const auto list = MustParse("# first\necho a \\\n b # trailing\n");
    REQUIRE(list->items.size() == 1);
    CHECK(list->items[0].first.commands[0]->words.size() == 3);
}

TEST_CASE("sh syntax: substitutions with spaces and parentheses stay one word", "[sh][syntax]")
{
    const auto list = MustParse("echo $(echo a; echo \")\") ${x:-a b} $((1 + (2)))");
    const Command& command = *list->items[0].first.commands[0];
    CHECK(command.words.size() == 4);
}

TEST_CASE("sh syntax: errors", "[sh][syntax]")
{
    CHECK_FALSE(Fails("if a; then b").empty());
    CHECK_FALSE(Fails("echo 'open").empty());
    CHECK_FALSE(Fails("echo \"open").empty());
    CHECK_FALSE(Fails("fi").empty());
    CHECK_FALSE(Fails("a | | b").empty());
    CHECK_FALSE(Fails("echo >").empty());
    CHECK_FALSE(Fails("case x in a) b;; ").empty());
    CHECK_FALSE(Fails("for 1x in a; do b; done").empty());
}

TEST_CASE("sh syntax: reserved words are plain after the first word", "[sh][syntax]")
{
    const auto list = MustParse("echo if then fi done }");
    CHECK(list->items[0].first.commands[0]->words.size() == 6);
}

TEST_CASE("sh syntax: negation", "[sh][syntax]")
{
    const auto list = MustParse("! grep x f");
    CHECK(list->items[0].first.negate);
}
