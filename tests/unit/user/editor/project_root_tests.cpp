#include <catch2/catch_test_macros.hpp>

#include "user/editor/project_root.h"

#include <set>
#include <string>

using namespace FeatherOS::Editor;

namespace
{

ExistsFn Has(std::set<std::string> paths)
{
    return [paths = std::move(paths)](const std::string& path) { return paths.count(path) != 0; };
}

} // namespace

TEST_CASE("project root: a file in the project root keeps that folder", "[editor][root]")
{
    const ExistsFn exists = Has({"/opt/work/hello/Makefile"});
    CHECK(FolderForFile("/opt/work/hello/main.cpp", "/home/feather", exists) == "/opt/work/hello");
}

TEST_CASE("project root: a file in src/ walks up to the marker", "[editor][root]")
{
    const ExistsFn exists = Has({"/opt/work/hello/CMakeLists.txt"});
    CHECK(FolderForFile("/opt/work/hello/src/deep/main.cpp", "/home/feather", exists) ==
          "/opt/work/hello");
}

TEST_CASE("project root: .git and the nearest marker win", "[editor][root]")
{
    const ExistsFn exists = Has({"/p/.git", "/p/sub/build.ninja"});
    CHECK(ProjectRootOf("/p/sub/x", exists) == "/p/sub");
    CHECK(ProjectRootOf("/p/other", exists) == "/p");
}

TEST_CASE("project root: no marker gives the file's own directory", "[editor][root]")
{
    const ExistsFn exists = Has({});
    CHECK(FolderForFile("/opt/work/loose/a.txt", "/home/feather", exists) == "/opt/work/loose");
    CHECK(FolderForFile("/a.txt", "/home/feather", exists) == "/");
}

TEST_CASE("project root: the walk stops at the root folder", "[editor][root]")
{
    CHECK(ProjectRootOf("/x/y", Has({"/Makefile"})) == "/");
    CHECK(ProjectRootOf("/", Has({})) == "/");
    CHECK(FolderForFile("/a.txt", "/home", Has({"/.git"})) == "/");
}

TEST_CASE("project root: a file inside the current folder changes nothing", "[editor][root]")
{
    const ExistsFn exists = Has({"/home/feather/proj/Makefile"});
    CHECK(FolderForFile("/home/feather/proj/a.c", "/home/feather", exists) == "/home/feather");
    CHECK(FolderForFile("/home/feather2/a.c", "/home/feather", Has({})) == "/home/feather2");
    CHECK(FolderForFile("/anything/a.c", "/", exists) == "/");
}
