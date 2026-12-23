#include "scene/diff.h"
#include "scene/golden.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <unistd.h>

namespace
{

using FeatherOS::Testing::CompareGolden;
using FeatherOS::Testing::LineDiff;

std::string Numbered(int count)
{
    std::string text;
    for (int line = 1; line <= count; ++line)
    {
        text += "line " + std::to_string(line) + "\n";
    }
    return text;
}

class TempDirectory
{
public:
    TempDirectory()
        : m_path(std::filesystem::temp_directory_path() /
                 ("featheros_golden_test_" + std::to_string(getpid())))
    {
        std::filesystem::remove_all(m_path);
        std::filesystem::create_directories(m_path);
    }
    ~TempDirectory()
    {
        std::filesystem::remove_all(m_path);
    }
    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;

    std::string Golden() const
    {
        return (m_path / "golden").string();
    }
    std::string Actual() const
    {
        return (m_path / "actual").string();
    }

private:
    std::filesystem::path m_path;
};

std::string Slurp(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

void Store(const std::string& path, const std::string& text)
{
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

} // namespace

TEST_CASE("harness diff: equal texts give no diff", "[harness]")
{
    CHECK(LineDiff("a\nb\n", "a\nb\n").empty());
    CHECK(LineDiff("", "").empty());
}

TEST_CASE("harness diff: a changed line is a removal and an addition with context", "[harness]")
{
    const std::string diff = LineDiff("a\nb\nc\nd\ne\nf\ng\n", "a\nb\nc\nX\ne\nf\ng\n");
    CHECK(diff == "  2: b\n  3: c\n- 4: d\n+ 4: X\n  5: e\n  6: f\n");
}

TEST_CASE("harness diff: an added line shows its number in the actual text", "[harness]")
{
    CHECK(LineDiff("a\nb\n", "a\nnew\nb\n") == "  1: a\n+ 2: new\n  2: b\n");
}

TEST_CASE("harness diff: a removed line shows its number in the expected text", "[harness]")
{
    CHECK(LineDiff("a\ngone\nb\n", "a\nb\n") == "  1: a\n- 2: gone\n  3: b\n");
}

TEST_CASE("harness diff: far changes are two hunks with a gap between", "[harness]")
{
    std::string expected = Numbered(12);
    std::string actual = expected;
    actual.replace(actual.find("line 2\n"), 6, "line two");
    actual.replace(actual.find("line 11\n"), 7, "line eleven");
    const std::string diff = LineDiff(expected, actual);
    CHECK(diff.find("...\n") != std::string::npos);
    CHECK(diff.find("- 2: line 2\n+ 2: line two\n") != std::string::npos);
    CHECK(diff.find("- 11: line 11\n+ 11: line eleven\n") != std::string::npos);
    CHECK(diff.find("line 6") == std::string::npos);
}

TEST_CASE("harness diff: a long diff is cut with a count of what is left", "[harness]")
{
    const std::string diff = LineDiff(Numbered(100), "", 10);
    size_t lines = 0;
    for (const char c : diff)
    {
        lines += c == '\n' ? 1 : 0;
    }
    CHECK(lines == 11);
    CHECK(diff.starts_with("- 1: line 1\n"));
    CHECK(diff.ends_with("... 90 more\n"));
}

TEST_CASE("harness diff: a missing final newline is a difference", "[harness]")
{
    const std::string diff = LineDiff("a\nb\n", "a\nb");
    CHECK_FALSE(diff.empty());
    CHECK(diff.find("<no newline>") != std::string::npos);
}

TEST_CASE("harness golden: a missing golden fails and names the variable", "[harness]")
{
    const TempDirectory directory;
    const auto result = CompareGolden(directory.Golden(), directory.Actual(), "gone", "x\n", false);
    CHECK_FALSE(result.ok);
    CHECK(result.message.find("FEATHEROS_UI_UPDATE_TREE") != std::string::npos);
    CHECK(Slurp(directory.Actual() + "/gone.actual.tree") == "x\n");
}

TEST_CASE("harness golden: an equal tree passes and writes nothing", "[harness]")
{
    const TempDirectory directory;
    Store(directory.Golden() + "/same.tree", "x\n");
    const auto result = CompareGolden(directory.Golden(), directory.Actual(), "same", "x\n", false);
    CHECK(result.ok);
    CHECK(result.message.empty());
    CHECK_FALSE(std::filesystem::exists(directory.Actual() + "/same.actual.tree"));
}

TEST_CASE("harness golden: a different tree fails with the diff and keeps the actual one",
          "[harness]")
{
    const TempDirectory directory;
    Store(directory.Golden() + "/diff.tree", "a\nb\n");
    const auto result =
        CompareGolden(directory.Golden(), directory.Actual(), "diff", "a\nB\n", false);
    CHECK_FALSE(result.ok);
    CHECK(result.message.find("- 2: b\n+ 2: B\n") != std::string::npos);
    CHECK(result.message.find("diff.actual.tree") != std::string::npos);
    CHECK(Slurp(directory.Actual() + "/diff.actual.tree") == "a\nB\n");
    CHECK(Slurp(directory.Golden() + "/diff.tree") == "a\nb\n");
}

TEST_CASE("harness golden: the update switch rewrites the golden and says so", "[harness]")
{
    const TempDirectory directory;
    Store(directory.Golden() + "/new.tree", "old\n");
    const auto rewritten =
        CompareGolden(directory.Golden(), directory.Actual(), "new", "new\n", true);
    CHECK(rewritten.ok);
    CHECK(rewritten.message.find("rewritten") != std::string::npos);
    CHECK(Slurp(directory.Golden() + "/new.tree") == "new\n");

    const auto created =
        CompareGolden(directory.Golden(), directory.Actual(), "fresh", "fresh\n", true);
    CHECK(created.ok);
    CHECK(created.message.find("written") != std::string::npos);
    CHECK(Slurp(directory.Golden() + "/fresh.tree") == "fresh\n");
}
