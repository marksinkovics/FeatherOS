#include "check.h"
#include <filesystem>

namespace fs = std::filesystem;

TEST_MAIN("path_ops")
{
    fs::path p = "/usr/lib/../bin//tool.tar.gz";
    CHECK(p.is_absolute());
    CHECK(p.lexically_normal() == "/usr/bin/tool.tar.gz");
    CHECK(p.extension() == ".gz");
    CHECK(p.stem() == "tool.tar");
    CHECK(p.replace_extension(".z").string() == "/usr/lib/../bin//tool.tar.z");
    fs::path q = fs::path("a") / "b" / "c.txt";
    CHECK(q.string() == "a/b/c.txt");
    CHECK(q.relative_path() == q);
    CHECK(q.has_parent_path());
    CHECK(fs::path("/a/b/c").lexically_relative("/a") == "b/c");
    int n = 0;
    for (const auto &part : fs::path("/x/y/z"))
        n++;
    CHECK(n == 4);
}
