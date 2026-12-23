#include <catch2/catch_test_macros.hpp>

#include "user/sh/words.h"

#include <map>
#include <string>
#include <vector>

using namespace FeatherOS::User::Sh;

namespace
{

class FakeHost : public ExpansionHost
{
public:
    bool Get(const std::string& name, std::string* value) override
    {
        const auto found = variables.find(name);
        if (found == variables.end())
        {
            value->clear();
            return false;
        }
        *value = found->second;
        return true;
    }
    bool Set(const std::string& name, const std::string& value) override
    {
        variables[name] = value;
        return true;
    }
    std::vector<std::string> Positionals() override { return positional; }
    std::string Substitute(const std::string& script) override
    {
        substituted.push_back(script);
        return output;
    }
    bool NoUnset() override { return nounset; }
    bool NoGlob() override { return true; }

    std::map<std::string, std::string> variables;
    std::vector<std::string> positional;
    std::vector<std::string> substituted;
    std::string output = "out\n";
    bool nounset = false;
};

std::vector<std::string> Fields(FakeHost& host, const std::string& raw)
{
    std::vector<std::string> fields;
    std::string error;
    INFO(raw << " -> " << error);
    REQUIRE(ExpandWord(host, raw, &fields, &error));
    return fields;
}

std::string One(FakeHost& host, const std::string& raw)
{
    std::string result;
    std::string error;
    REQUIRE(ExpandString(host, raw, &result, &error));
    return result;
}

using Strings = std::vector<std::string>;

} // namespace

TEST_CASE("sh words: quoting", "[sh][words]")
{
    FakeHost host;
    host.variables["x"] = "a b";
    CHECK(Fields(host, "plain") == Strings{"plain"});
    CHECK(Fields(host, "'$x  y'") == Strings{"$x  y"});
    CHECK(Fields(host, "\"$x  y\"") == Strings{"a b  y"});
    CHECK(Fields(host, "a\\ b") == Strings{"a b"});
    CHECK(Fields(host, "\\$x") == Strings{"$x"});
    CHECK(Fields(host, "\"\\$x \\\\ \\q\"") == Strings{"$x \\ \\q"});
    CHECK(Fields(host, "a'b'\"c\"") == Strings{"abc"});
    CHECK(Fields(host, "\"\"") == Strings{""});
    CHECK(Fields(host, "''x") == Strings{"x"});
}

TEST_CASE("sh words: unquoted expansion splits, quoted does not", "[sh][words]")
{
    FakeHost host;
    host.variables["x"] = "  a  b\tc ";
    CHECK(Fields(host, "$x") == Strings{"a", "b", "c"});
    CHECK(Fields(host, "\"$x\"") == Strings{"  a  b\tc "});
    CHECK(Fields(host, "p$x") == Strings{"p", "a", "b", "c"});
    CHECK(Fields(host, "$empty").empty());
    CHECK(Fields(host, "\"$empty\"") == Strings{""});
    host.variables["IFS"] = ":";
    host.variables["y"] = "a:b::c";
    CHECK(Fields(host, "$y") == Strings{"a", "b", "c"});
}

TEST_CASE("sh words: parameters and specials", "[sh][words]")
{
    FakeHost host;
    host.variables["name"] = "feather";
    host.variables["?"] = "3";
    host.variables["#"] = "2";
    host.variables["1"] = "first";
    CHECK(One(host, "$name-${name}s") == "feather-feathers");
    CHECK(One(host, "$? $# $1") == "3 2 first");
    CHECK(One(host, "${#name}") == "7");
    CHECK(One(host, "$ x") == "$ x");
    CHECK(One(host, "a$") == "a$");
}

TEST_CASE("sh words: positional parameters", "[sh][words]")
{
    FakeHost host;
    host.positional = {"a b", "c"};
    CHECK(Fields(host, "\"$@\"") == Strings{"a b", "c"});
    CHECK(Fields(host, "$@") == Strings{"a", "b", "c"});
    CHECK(Fields(host, "\"$*\"") == Strings{"a b c"});
    CHECK(Fields(host, "x\"$@\"y") == Strings{"xa b", "cy"});
    host.positional.clear();
    CHECK(Fields(host, "\"$@\"").empty());
    CHECK(Fields(host, "a\"$@\"").size() == 1);
}

TEST_CASE("sh words: parameter operators", "[sh][words]")
{
    FakeHost host;
    host.variables["set"] = "v";
    host.variables["null"] = "";
    CHECK(One(host, "${set:-d}${null:-d}${unset:-d}") == "vdd");
    CHECK(One(host, "${set-d}${null-d}${unset-d}") == "vd");
    CHECK(One(host, "${set:+alt}${null:+alt}${unset:+alt}") == "alt");
    CHECK(One(host, "${set+alt}${null+alt}${unset+alt}") == "altalt");
    CHECK(One(host, "${made:=val}") == "val");
    CHECK(host.variables["made"] == "val");
    std::string result;
    std::string error;
    CHECK_FALSE(ExpandString(host, "${unset:?gone}", &result, &error));
    CHECK(error == "unset: gone");
    CHECK_FALSE(ExpandString(host, "${unset:?}", &result, &error));
    CHECK(error == "unset: parameter null or not set");
}

TEST_CASE("sh words: trimming patterns", "[sh][words]")
{
    FakeHost host;
    host.variables["f"] = "dir/sub/name.tar.gz";
    CHECK(One(host, "${f%.gz}") == "dir/sub/name.tar");
    CHECK(One(host, "${f%%.*}") == "dir/sub/name");
    CHECK(One(host, "${f#*/}") == "sub/name.tar.gz");
    CHECK(One(host, "${f##*/}") == "name.tar.gz");
    CHECK(One(host, "${f%x}") == "dir/sub/name.tar.gz");
    CHECK(One(host, "${f%\".gz\"}") == "dir/sub/name.tar");
}

TEST_CASE("sh words: nounset", "[sh][words]")
{
    FakeHost host;
    host.nounset = true;
    std::string result;
    std::string error;
    CHECK_FALSE(ExpandString(host, "$nope", &result, &error));
    CHECK(error == "nope: unbound variable");
    CHECK(ExpandString(host, "${nope:-ok}", &result, &error));
    CHECK(result == "ok");
}

TEST_CASE("sh words: command substitution", "[sh][words]")
{
    FakeHost host;
    host.output = "one two\n\n";
    CHECK(Fields(host, "$(cmd arg)") == Strings{"one", "two"});
    CHECK(host.substituted.back() == "cmd arg");
    CHECK(Fields(host, "\"$(cmd)\"") == Strings{"one two"});
    CHECK(Fields(host, "`cmd2`") == Strings{"one", "two"});
    CHECK(host.substituted.back() == "cmd2");
    CHECK(One(host, "$(echo \")\")") == "one two");
    CHECK(host.substituted.back() == "echo \")\"");
}

TEST_CASE("sh words: arithmetic", "[sh][words]")
{
    FakeHost host;
    host.variables["n"] = "5";
    CHECK(One(host, "$((1 + 2 * 3))") == "7");
    CHECK(One(host, "$((n * (n - 1) / 2))") == "10");
    CHECK(One(host, "$(($n % 3))") == "2");
    CHECK(One(host, "$((n > 3 ? 10 : 20))") == "10");
    CHECK(One(host, "$((1 << 4 | 1))") == "17");
    CHECK(One(host, "$((-n + 0x10))") == "11");
    CHECK(One(host, "$((unset + 1))") == "1");
    CHECK(One(host, "$((3 == 3 && 2 != 3))") == "1");
    std::string result;
    std::string error;
    CHECK_FALSE(ExpandString(host, "$((1 / 0))", &result, &error));
    CHECK(error == "division by zero");
    CHECK_FALSE(ExpandString(host, "$((1 +))", &result, &error));
}

TEST_CASE("sh words: tilde", "[sh][words]")
{
    FakeHost host;
    host.variables["HOME"] = "/home/me";
    CHECK(One(host, "~") == "/home/me");
    CHECK(One(host, "~/x") == "/home/me/x");
    CHECK(One(host, "a~") == "a~");
    CHECK(One(host, "\"~\"") == "~");
}

TEST_CASE("sh words: here-document expansion", "[sh][words]")
{
    FakeHost host;
    host.variables["x"] = "v";
    std::string result;
    std::string error;
    REQUIRE(ExpandHereDocument(host, "a $x \"q\" 'r' \\$x \\n $(c)\n", &result, &error));
    CHECK(result == "a v \"q\" 'r' $x \\n out\n");
}

TEST_CASE("sh words: pattern matching", "[sh][words]")
{
    CHECK(MatchPattern("*.c", "main.c"));
    CHECK_FALSE(MatchPattern("*.c", "main.cc"));
    CHECK(MatchPattern("a?c", "abc"));
    CHECK(MatchPattern("[a-c]x", "bx"));
    CHECK_FALSE(MatchPattern("[!a-c]x", "bx"));
    CHECK(MatchPattern("[]]", "]"));
    CHECK(MatchPattern("a*b*c", "aXXbYYc"));
    CHECK_FALSE(MatchPattern("a*b*c", "aXXbYY"));
    CHECK(MatchPattern("\\*", "*"));
    CHECK_FALSE(MatchPattern("\\*", "x"));
    CHECK(MatchPattern("*", ""));
    CHECK(MatchPattern("[", "["));
    CHECK(MatchPattern("", ""));
    CHECK_FALSE(MatchPattern("", "a"));
}
