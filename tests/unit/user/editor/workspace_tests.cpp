#include "user/editor/workspace.h"

#include <catch2/catch_test_macros.hpp>

using namespace FeatherOS::Editor;

TEST_CASE("workspace adds and removes roots", "[editor][workspace]")
{
    Workspace workspace;
    CHECK(workspace.AddRoot("/home/a"));
    CHECK_FALSE(workspace.AddRoot("/home/a/"));
    CHECK_FALSE(workspace.AddRoot(""));
    CHECK_FALSE(workspace.Multi());
    CHECK(workspace.AddRoot("/home/b"));
    CHECK(workspace.Multi());
    CHECK(workspace.Selected() == "/home/a");
    CHECK(workspace.RemoveRoot("/home/a"));
    CHECK_FALSE(workspace.RemoveRoot("/home/a"));
    CHECK(workspace.Selected() == "/home/b");
    CHECK(workspace.Roots().size() == 1);
    workspace.Replace("/x");
    CHECK(workspace.Roots() == std::vector<std::string>{"/x"});
}

TEST_CASE("workspace finds the root of a path", "[editor][workspace]")
{
    Workspace workspace;
    workspace.AddRoot("/p/app");
    workspace.AddRoot("/p/app/sub");
    workspace.AddRoot("/p/other");
    CHECK(workspace.RootOf("/p/app/main.cpp") == "/p/app");
    CHECK(workspace.RootOf("/p/app/sub/x.cpp") == "/p/app/sub");
    CHECK(workspace.RootOf("/p/application/x.cpp").empty());
    CHECK(workspace.RootOf("/p/other") == "/p/other");
    CHECK(workspace.RootOf("/etc/passwd").empty());
}

TEST_CASE("the active root follows the focused file", "[editor][workspace]")
{
    Workspace workspace;
    workspace.AddRoot("/p/a");
    workspace.AddRoot("/p/b");
    CHECK(workspace.Active("") == "/p/a");
    workspace.Select("/p/b/src/x.c");
    CHECK(workspace.Selected() == "/p/b");
    CHECK(workspace.Active("") == "/p/b");
    CHECK(workspace.Active("/p/a/main.c") == "/p/a");
    CHECK(workspace.Active("/tmp/loose.c") == "/p/b");
    workspace.Select("/tmp/loose.c");
    CHECK(workspace.Selected() == "/p/b");
}

TEST_CASE("workspace keeps breakpoints per root", "[editor][workspace]")
{
    Workspace workspace;
    workspace.AddRoot("/p/a");
    workspace.AddRoot("/p/b");
    workspace.SetBreakpoints({{"/p/a/x.c", 3}, {"/p/b/y.c", 5}, {"/tmp/z.c", 1}, {"/p/a/w.c", 0}});
    CHECK(workspace.BreakpointsOf("/p/a").size() == 2);
    CHECK(workspace.BreakpointsOf("/p/b") == std::vector<Bookmark>{{"/p/b/y.c", 5}});
    CHECK(workspace.OutsideBreakpoints() == std::vector<Bookmark>{{"/tmp/z.c", 1}});
    CHECK(workspace.AllBreakpoints().size() == 4);
    workspace.RemoveRoot("/p/a");
    CHECK(workspace.BreakpointsOf("/p/a").empty());
    CHECK(workspace.AllBreakpoints().size() == 2);
}

TEST_CASE("other files are the open files under no root", "[editor][workspace]")
{
    Workspace workspace;
    workspace.AddRoot("/p/a");
    const std::vector<std::string> open{"/p/a/x", "/q/loose", "", "/q/loose", "/r/other"};
    CHECK(workspace.OtherFiles(open) == std::vector<std::string>{"/q/loose", "/r/other"});
}

TEST_CASE("workspace persists and skips missing roots", "[editor][workspace]")
{
    Workspace workspace;
    workspace.AddRoot("/p/a");
    workspace.AddRoot("/p/b");
    workspace.AddRoot("/p/gone");
    workspace.Select("/p/b");
    const std::string text = workspace.Serialize();
    const Workspace same = Workspace::Parse(text, nullptr);
    CHECK(same.Roots() == workspace.Roots());
    CHECK(same.Selected() == "/p/b");
    const Workspace partial =
        Workspace::Parse(text, [](const std::string& path) { return path != "/p/gone"; });
    CHECK(partial.Roots() == std::vector<std::string>{"/p/a", "/p/b"});
    const Workspace dropped =
        Workspace::Parse("root\t/p/a\nselected\t/p/zzz\nroot\trelative\n", nullptr);
    CHECK(dropped.Roots() == std::vector<std::string>{"/p/a"});
    CHECK(dropped.Selected() == "/p/a");
}
