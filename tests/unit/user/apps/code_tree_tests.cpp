#include <catch2/catch_test_macros.hpp>

#include "user/apps/code/tree.h"

#include <map>
#include <string>
#include <vector>

using namespace FeatherOS::CodeApp;

namespace
{

struct Disk
{
    std::map<std::string, std::vector<TreeEntry>> folders;
    int reads = 0;

    FileTree Make()
    {
        return FileTree(
            [this](const std::string& path, std::vector<TreeEntry>* entries)
            {
                ++reads;
                const auto found = folders.find(path);
                if (found == folders.end())
                {
                    return false;
                }
                *entries = found->second;
                return true;
            });
    }
};

Disk Project()
{
    Disk disk;
    disk.folders["/p"] = {{"zeta.md", false, false},
                          {"src", true, false},
                          {".git", true, true},
                          {"main.c", false, false},
                          {"CMakeLists.txt", false, false}};
    disk.folders["/p/src"] = {
        {"util.h", false, false}, {"util.c", false, false}, {"deep", true, false}};
    disk.folders["/p/src/deep"] = {{"leaf.c", false, false}};
    disk.folders["/p/.git"] = {{"HEAD", false, false}};
    return disk;
}

std::vector<std::string> Names(const FileTree& tree)
{
    std::vector<std::string> names;
    for (const TreeRow& row : tree.Rows())
    {
        names.push_back(std::string(row.depth * 2, ' ') + row.name);
    }
    return names;
}

} // namespace

TEST_CASE("code tree: folders come first, each group by name, and nothing below is listed",
          "[code]")
{
    Disk disk = Project();
    FileTree tree = disk.Make();
    tree.SetRoot("/p");
    CHECK(Names(tree) ==
          std::vector<std::string>{".git", "src", "CMakeLists.txt", "main.c", "zeta.md"});
    CHECK(tree.Rows()[0].hidden);
    CHECK_FALSE(tree.Rows()[1].expanded);
    CHECK(disk.reads == 1);
}

TEST_CASE("code tree: a folder lists when opened and its rows follow it", "[code]")
{
    Disk disk = Project();
    FileTree tree = disk.Make();
    tree.SetRoot("/p");
    REQUIRE(tree.Expand(1));
    CHECK(Names(tree) == std::vector<std::string>{".git", "src", "  deep", "  util.c", "  util.h",
                                                  "CMakeLists.txt", "main.c", "zeta.md"});
    CHECK(tree.Rows()[1].expanded);
    CHECK(tree.ParentOf(3) == 1);
    CHECK(tree.ParentOf(1) == FileTree::None);
    CHECK_FALSE(tree.Expand(1));
    CHECK(tree.Toggle(1));
    CHECK(tree.Rows().size() == 5);
    CHECK_FALSE(tree.Collapse(1));
    CHECK_FALSE(tree.Expand(4));
}

TEST_CASE("code tree: reveal opens every folder on the way and a path outside is refused", "[code]")
{
    Disk disk = Project();
    FileTree tree = disk.Make();
    tree.SetRoot("/p");
    REQUIRE(tree.Reveal("/p/src/deep/leaf.c"));
    CHECK(tree.IndexOf("/p/src/deep/leaf.c") != FileTree::None);
    CHECK(tree.Rows()[tree.IndexOf("/p/src/deep")].expanded);
    CHECK_FALSE(tree.Reveal("/q/x.c"));
    CHECK_FALSE(tree.Reveal("/p"));
    CHECK_FALSE(tree.Reveal("/pp/x.c"));
}

TEST_CASE("code tree: refresh lists again, and a folder that went away closes", "[code]")
{
    Disk disk = Project();
    FileTree tree = disk.Make();
    tree.SetRoot("/p");
    REQUIRE(tree.Reveal("/p/src/deep/leaf.c"));
    const int before = disk.reads;
    disk.folders["/p"].push_back({"new.c", false, false});
    tree.Refresh();
    CHECK(disk.reads > before);
    CHECK(tree.IndexOf("/p/new.c") != FileTree::None);
    disk.folders.erase("/p/src/deep");
    disk.folders["/p/src"].erase(disk.folders["/p/src"].begin() + 2);
    tree.Refresh();
    CHECK(tree.IndexOf("/p/src/deep") == FileTree::None);
    CHECK(tree.IndexOf("/p/src/util.c") != FileTree::None);
}

TEST_CASE("code tree: an unreadable root has no rows and the root '/' joins without a double slash",
          "[code]")
{
    Disk disk;
    disk.folders["/"] = {{"a", true, false}};
    disk.folders["/a"] = {{"b.c", false, false}};
    FileTree tree = disk.Make();
    tree.SetRoot("/missing");
    CHECK(tree.Rows().empty());
    tree.SetRoot("/");
    REQUIRE(tree.Reveal("/a/b.c"));
    CHECK(tree.IndexOf("/a/b.c") != FileTree::None);
    CHECK(JoinPath("/", "x") == "/x");
    CHECK(JoinPath("/a", "x") == "/a/x");
}

TEST_CASE("code tree: file kinds by name", "[code]")
{
    CHECK(KindOf("main.c", false) == FileKind::Source);
    CHECK(KindOf("view.cpp", false) == FileKind::Source);
    CHECK(KindOf("a.swift", false) == FileKind::Source);
    CHECK(KindOf("util.h", false) == FileKind::Header);
    CHECK(KindOf("util.hpp", false) == FileKind::Header);
    CHECK(KindOf("CMakeLists.txt", false) == FileKind::Build);
    CHECK(KindOf("Makefile", false) == FileKind::Build);
    CHECK(KindOf("build.ninja", false) == FileKind::Build);
    CHECK(KindOf("x.cmake", false) == FileKind::Build);
    CHECK(KindOf("README.md", false) == FileKind::Doc);
    CHECK(KindOf("notes.txt", false) == FileKind::Doc);
    CHECK(KindOf("data.bin", false) == FileKind::Other);
    CHECK(KindOf(".gitignore", false) == FileKind::Other);
    CHECK(KindOf("src", true) == FileKind::Folder);
}
