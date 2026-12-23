#include <catch2/catch_test_macros.hpp>

#include "libcxx/include/filesystem"

#include <stdio.h>
#include <unistd.h>

namespace
{
namespace fstd = featheros_std;
namespace fs = featheros_std::filesystem;
} // namespace

TEST_CASE("path decomposition", "[libcxx][filesystem]")
{
    const fs::path p("/usr/lib/libfoo.so.1");
    CHECK(p.filename().string() == "libfoo.so.1");
    CHECK(p.stem().string() == "libfoo.so");
    CHECK(p.extension().string() == ".1");
    CHECK(p.parent_path().string() == "/usr/lib");
    CHECK(p.root_directory().string() == "/");
    CHECK(p.is_absolute());
    CHECK(fs::path("a/b").is_relative());
    CHECK(fs::path("a/b").lexically_normal().string() == "a/b");
    CHECK(fs::path("a/./b/../c").lexically_normal().string() == "a/c");
    CHECK((fs::path("a") / "b" / "c.txt").string() == "a/b/c.txt");
    CHECK((fs::path("a") / "/abs").string() == "/abs");
    CHECK(fs::path("a/b.txt").replace_extension(".md").string() == "a/b.md");
    CHECK(fs::path("/a/b/c").lexically_relative("/a").string() == "b/c");
}

TEST_CASE("path iterates elements", "[libcxx][filesystem]")
{
    fstd::string joined;
    for (const auto& part : fs::path("/a/b/c"))
    {
        joined += "[" + part.string() + "]";
    }
    CHECK(joined == "[/][a][b][c]");
}

TEST_CASE("files and directories", "[libcxx][filesystem]")
{
    char name[40];
    snprintf(name, sizeof(name), "fs_test_%d", static_cast<int>(getpid()));
    const fs::path root = fs::temp_directory_path() / name;
    fs::remove_all(root);
    CHECK(fs::create_directories(root / "a" / "b"));
    CHECK(fs::is_directory(root / "a"));
    CHECK_FALSE(fs::exists(root / "nope"));
    {
        FILE* file = fopen((root / "a" / "f.txt").c_str(), "w");
        REQUIRE(file != nullptr);
        fputs("hello", file);
        fclose(file);
    }
    CHECK(fs::file_size(root / "a" / "f.txt") == 5);
    CHECK(fs::is_regular_file(root / "a" / "f.txt"));
    fs::copy_file(root / "a" / "f.txt", root / "a" / "g.txt");
    fs::rename(root / "a" / "g.txt", root / "a" / "b" / "h.txt");
    size_t count = 0;
    for (const auto& entry : fs::recursive_directory_iterator(root))
    {
        (void)entry;
        count++;
    }
    CHECK(count == 4);
    size_t direct = 0;
    for (const auto& entry : fs::directory_iterator(root / "a"))
    {
        direct += entry.is_regular_file() ? 1 : 0;
    }
    CHECK(direct == 1);
    CHECK(fs::remove_all(root) == 5);
    CHECK_FALSE(fs::exists(root));
    fstd::error_code ec;
    CHECK(fs::file_size(root, ec) == static_cast<uintmax_t>(-1));
    CHECK(ec);
}
