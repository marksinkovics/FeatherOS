#include <catch2/catch_test_macros.hpp>

#include "user/tools/awk_engine.h"
#include "user/tools/diff_engine.h"
#include "user/tools/find_expr.h"
#include "user/tools/gzip_codec.h"
#include "user/tools/sed_engine.h"
#include "user/tools/tar_format.h"
#include "user/tools/text_ops.h"

using namespace FeatherOS::User::Tools;

namespace
{

std::string RunSed(const std::string& script, const std::string& input, bool quiet = false,
                   bool extended = false)
{
    Sed sed;
    std::string error;
    REQUIRE(sed.Compile(script, extended, &error));
    std::string out;
    REQUIRE(sed.Run(input, quiet, &out, &error));
    return out;
}

std::string RunAwk(const std::string& program, const std::string& input,
                   const std::string& separator = "")
{
    Awk awk;
    std::string error;
    REQUIRE(awk.Compile(program, &error));
    if (!separator.empty())
    {
        awk.SetFieldSeparator(separator);
    }
    std::string out;
    awk.Run({}, &input, &out);
    return out;
}

} // namespace

TEST_CASE("sed substitutes, deletes and addresses lines", "[tools][sed]")
{
    CHECK(RunSed("s/a/b/g", "banana\n") == "bbnbnb\n");
    CHECK(RunSed("2,3d", "1\n2\n3\n4\n") == "1\n4\n");
    CHECK(RunSed("/x/!d", "x1\ny\nx2\n") == "x1\nx2\n");
    CHECK(RunSed("s/\\(a\\)\\(b\\)/\\2\\1/", "ab\n") == "ba\n");
    CHECK(RunSed("s/(a+)/<\\1>/", "caab\n", false, true) == "c<aa>b\n");
    CHECK(RunSed("y/abc/xyz/", "aabbcc\n") == "xxyyzz\n");
    CHECK(RunSed("1i\\\nhead", "a\n") == "head\na\n");
    CHECK(RunSed("$a\\\ntail", "a\nb\n") == "a\nb\ntail\n");
    CHECK(RunSed("p", "a\n", true) == "a\n");
    CHECK(RunSed("$!N;P;D", "1\n2\n3\n") == "1\n2\n3\n");
    CHECK(RunSed("s/x/y/", "no newline") == "no newline");
}

TEST_CASE("awk fields, arrays, functions and printf", "[tools][awk]")
{
    CHECK(RunAwk("{ print $2 }", "a b c\nd e f\n") == "b\ne\n");
    CHECK(RunAwk("{ s += $1 } END { print s }", "1\n2\n3\n") == "6\n");
    CHECK(RunAwk("BEGIN { printf \"%05.1f|%-3s|%d\\n\", 3.14159, \"a\", 7 }", "") ==
          "003.1|a  |7\n");
    CHECK(RunAwk("function f(n) { return n < 2 ? n : f(n-1) + f(n-2) } BEGIN { print f(15) }",
                 "") == "610\n");
    CHECK(RunAwk("{ c[$1]++ } END { print c[\"a\"], c[\"b\"] }", "a\nb\na\n") == "2 1\n");
    CHECK(RunAwk("{ print $1 }", "a:b\n", ":") == "a\n");
    CHECK(RunAwk("{ gsub(/o/, \"0\"); print }", "foo\n") == "f00\n");
    CHECK(RunAwk("/b/,/c/ { print NR }", "a\nb\nx\nc\nd\n") == "2\n3\n4\n");
    CHECK(RunAwk("BEGIN { n = split(\"a,b,c\", p, \",\"); print n, p[3], length(\"xyz\"), "
                 "substr(\"hello\", 2, 3) }",
                 "") == "3 c 3 ell\n");
}

TEST_CASE("gzip round trips and reads the standard format", "[tools][gzip]")
{
    std::string text;
    for (int i = 0; i < 2000; ++i)
    {
        text += "line " + std::to_string(i % 37) + " of some repeated text\n";
    }
    const std::string packed = GzipCompress(text, "x.txt", 0);
    CHECK(packed.size() < text.size() / 2);
    CHECK(IsGzip(packed));
    std::string back;
    std::string error;
    REQUIRE(GzipDecompress(packed, &back, &error));
    CHECK(back == text);
    std::string damaged = packed;
    damaged[damaged.size() / 2] ^= 0x55;
    CHECK_FALSE(GzipDecompress(damaged, &back, &error));
    CHECK(Crc32(0, "123456789", 9) == 0xCBF43926u);
}

TEST_CASE("diff and patch round trip", "[tools][diff]")
{
    const std::string a = "one\ntwo\nthree\nfour\nfive\nsix\nseven\neight\nnine\nten\n";
    const std::string b = "one\n2\nthree\nfour\nfive\nsix\nseven\neight\nnine\nten\nplus";
    const std::string d = UnifiedDiff(a, b, "a/f", "b/f", 3);
    CHECK(d.find("-two") != std::string::npos);
    CHECK(d.find("\\ No newline at end of file") != std::string::npos);
    CHECK(UnifiedDiff(a, a, "x", "y", 3).empty());
    std::vector<FilePatch> patches;
    std::string error;
    REQUIRE(ParsePatch(d, &patches, &error));
    REQUIRE(patches.size() == 1);
    CHECK(StripComponents(patches[0].old_name, 1) == "f");
    bool missing = false;
    std::vector<std::string> lines = SplitLines(a, &missing);
    std::vector<long> offsets;
    REQUIRE(ApplyPatch(patches[0], false, &lines, &missing, &offsets, &error));
    CHECK(lines.back() == "plus");
    CHECK(missing);
    REQUIRE(ApplyPatch(patches[0], true, &lines, &missing, &offsets, &error));
    CHECK(lines[1] == "two");
    CHECK_FALSE(missing);
    size_t line = 0;
    CHECK(FirstDifference("abc\nd", "abc\ne", &line) == 5);
    CHECK(line == 2);
}

TEST_CASE("tar headers round trip with long names", "[tools][tar]")
{
    std::string archive;
    TarEntry file;
    file.name = "dir/" + std::string(150, 'n') + "/file.txt";
    file.size = 5;
    file.mtime = 1700000000;
    file.mode = 0640;
    archive += TarHeader(file) + "hello" + TarPadding(5);
    TarEntry dir;
    dir.name = "d";
    dir.type = '5';
    archive += TarHeader(dir);
    TarEntry link;
    link.name = "l";
    link.type = '2';
    link.link = std::string(130, 't');
    archive += TarHeader(link);
    archive += TarEnd();
    std::vector<TarEntry> entries;
    std::string error;
    REQUIRE(TarParse(archive, &entries, &error));
    REQUIRE(entries.size() == 3);
    CHECK(entries[0].name == file.name);
    CHECK(archive.substr(entries[0].offset, entries[0].size) == "hello");
    CHECK(entries[0].mode == 0640);
    CHECK(entries[1].type == '5');
    CHECK(entries[2].link == link.link);
    archive[10] ^= 1;
    entries.clear();
    CHECK_FALSE(TarParse(archive, &entries, &error));
}

TEST_CASE("find expressions", "[tools][find]")
{
    FindExpr expr;
    std::string error;
    REQUIRE(expr.Parse({"(", "-name", "*.c", "-o", "-name", "*.h", ")", "-type", "f"}, &error));
    int printed = 0;
    FindContext context;
    context.print = [](const FindFile&, bool, void* data) { ++*static_cast<int*>(data); };
    context.data = &printed;
    FindFile file;
    file.path = "./src/a.c";
    file.name = "a.c";
    CHECK(expr.Evaluate(file, &context));
    file.name = "a.o";
    CHECK_FALSE(expr.Evaluate(file, &context));
    file.name = "a.h";
    file.type = 'd';
    CHECK_FALSE(expr.Evaluate(file, &context));
    CHECK(printed == 1);
    FindExpr prune;
    REQUIRE(prune.Parse({"-name", ".git", "-prune", "-o", "-print", "-maxdepth", "3"}, &error));
    CHECK(prune.MaxDepth() == 3);
    file.name = ".git";
    prune.Evaluate(file, &context);
    CHECK(context.pruned);
    CHECK_FALSE(expr.Parse({"-bogus"}, &error));
}

TEST_CASE("tr, cut, uniq and expr", "[tools][text]")
{
    TrOptions options;
    CHECK(Translate("hello", ExpandTrSet("a-y"), ExpandTrSet("b-z"), options) == "ifmmp");
    CHECK(Translate("a1b2", ExpandTrSet("[:digit:]"), "", TrOptions{false, true, false}) == "ab");
    CHECK(Translate("aabbb", ExpandTrSet("ab"), "", TrOptions{false, false, true}) == "ab");
    CHECK(ExpandTrSet("\\n") == "\n");
    std::vector<Range> ranges;
    REQUIRE(ParseCutList("1,3-4", &ranges));
    std::string out;
    CHECK(CutLine("a:b:c:d", ranges, ':', true, false, &out));
    CHECK(out == "a:c:d");
    CHECK(CutLine("abcdef", ranges, 0, false, false, &out));
    CHECK(out == "acd");
    UniqOptions uniq;
    CHECK(Uniq("a\na\nb\n", uniq) == "a\nb\n");
    uniq.count = true;
    CHECK(Uniq("a\na\nb\n", uniq) == "      2 a\n      1 b\n");
    std::string result;
    std::string error;
    CHECK(Expr({"2", "+", "3", "*", "4"}, &result, &error) == 0);
    CHECK(result == "14");
    CHECK(Expr({"abc", ":", "a\\(.*\\)"}, &result, &error) == 0);
    CHECK(result == "bc");
    CHECK(Expr({"1", "=", "2"}, &result, &error) == 1);
    CHECK(Expr({"1", "/", "0"}, &result, &error) == 2);
}
