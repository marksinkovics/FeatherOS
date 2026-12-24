#include <catch2/catch_test_macros.hpp>

#include "user/editor/checker.h"

#include <map>
#include <string>

using namespace FeatherOS::Editor;

namespace
{

struct Files
{
    std::map<std::string, std::string> files;

    ExistsFn Exists()
    {
        return [this](const std::string& path) { return files.count(path) != 0; };
    }

    ReadFn Read()
    {
        return [this](const std::string& path, std::string* text)
        {
            const auto found = files.find(path);
            if (found == files.end())
            {
                return false;
            }
            *text = found->second;
            return true;
        };
    }
};

} // namespace

TEST_CASE("checker: a command line splits at blanks and honours quotes", "[editor][checker]")
{
    const auto words = SplitCommand("cc -DNAME=\"a b\" 'x y' -I/inc  z\\ w");
    REQUIRE(words.size() == 5);
    CHECK(words[0] == "cc");
    CHECK(words[1] == "-DNAME=a b");
    CHECK(words[2] == "x y");
    CHECK(words[3] == "-I/inc");
    CHECK(words[4] == "z w");
    CHECK(SplitCommand("   ").empty());
}

TEST_CASE("checker: compile_commands.json entries, with command or arguments", "[editor][checker]")
{
    const auto entries = ParseCompileCommands(
        R"([{"directory":"/p","command":"cc -c a.c -o a.o","file":"a.c","extra":[1,{"x":2}]},
            {"directory":"/p","arguments":["c++","-std=c++17","-c","b.cpp"],"file":"b.cpp"},
            {"file":"nocommand.c"}])");
    REQUIRE(entries.size() == 2);
    CHECK(entries[0].directory == "/p");
    CHECK(entries[0].file == "a.c");
    CHECK(entries[0].arguments.size() == 5);
    CHECK(entries[1].arguments[1] == "-std=c++17");
    CHECK(ParseCompileCommands("not json").empty());
    CHECK(ParseCompileCommands("[{\"file\":\"x").empty());
}

TEST_CASE("checker: defaults per language", "[editor][checker]")
{
    Files files;
    const CheckPlan c = PlanCheck(Language::C, "/p/a.c", "/p", files.Read(), files.Exists());
    CHECK(c.argv == std::vector<std::string>{"cc", "-fsyntax-only", "/p/a.c"});
    CHECK(c.directory == "/p");
    const CheckPlan cpp = PlanCheck(Language::Cpp, "/p/a.cpp", "/p", files.Read(), files.Exists());
    CHECK(cpp.argv == std::vector<std::string>{"c++", "-fsyntax-only", "/p/a.cpp"});
    const CheckPlan swift =
        PlanCheck(Language::Swift, "/p/a.swift", "/p", files.Read(), files.Exists());
    CHECK(swift.argv == std::vector<std::string>{"swiftc", "-typecheck", "/p/a.swift"});
    CHECK(PlanCheck(Language::Plain, "/p/a.txt", "/p", files.Read(), files.Exists()).argv.empty());
    const CheckPlan header = PlanCheck(Language::C, "/p/a.h", "/p", files.Read(), files.Exists());
    CHECK(header.argv.empty());
    CHECK_FALSE(header.note.empty());
}

TEST_CASE("checker: the compile database supplies the flags", "[editor][checker]")
{
    Files files;
    files.files["/p/compile_commands.json"] =
        R"([{"directory":"/p/build","command":"cc -Wall -I../inc -MD -MF a.d -c ../a.c -o a.o","file":"../a.c"}])";
    const CheckPlan plan = PlanCheck(Language::C, "/p/a.c", "/p", files.Read(), files.Exists());
    CHECK(plan.argv == std::vector<std::string>{"cc", "-fsyntax-only", "-Wall", "-I../inc",
                                                "../a.c"});
    CHECK(plan.directory == "/p/build");
    const CheckPlan other = PlanCheck(Language::C, "/p/b.c", "/p", files.Read(), files.Exists());
    CHECK(other.argv.front() == "cc");
    CHECK(other.argv.back() == "/p/b.c");
    CHECK(other.directory == "/p");
}
