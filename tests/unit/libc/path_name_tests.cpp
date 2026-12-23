#include <catch2/catch_test_macros.hpp>

#include "libc/path_name.h"

#include <cstring>
#include <string>

namespace
{

std::string Base(const char* path)
{
    char copy[64];
    std::strcpy(copy, path);
    return FeatherOS::LibC::PathBaseName(copy);
}

std::string Dir(const char* path)
{
    char copy[64];
    std::strcpy(copy, path);
    return FeatherOS::LibC::PathDirName(copy);
}

} // namespace

TEST_CASE("basename and dirname follow the POSIX table", "[libc][path_name]")
{
    struct Row
    {
        const char* path;
        const char* dir;
        const char* base;
    };
    const Row rows[] = {
        {"/usr/lib", "/usr", "lib"}, {"/usr/", "/", "usr"},   {"usr", ".", "usr"},
        {"/", "/", "/"},             {".", ".", "."},         {"..", ".", ".."},
        {"", ".", "."},              {"//", "/", "/"},        {"///", "/", "/"},
        {"a//b", "a", "b"},          {"/a", "/", "a"},        {"a/b/", "a", "b"},
        {"a/b//", "a", "b"},         {"//a//b//", "//a", "b"}, {"/a/b/c", "/a/b", "c"},
    };
    for (const Row& row : rows)
    {
        INFO(row.path);
        CHECK(Dir(row.path) == row.dir);
        CHECK(Base(row.path) == row.base);
    }
}

TEST_CASE("a null path gives the current directory", "[libc][path_name]")
{
    CHECK(std::string(FeatherOS::LibC::PathBaseName(nullptr)) == ".");
    CHECK(std::string(FeatherOS::LibC::PathDirName(nullptr)) == ".");
}
