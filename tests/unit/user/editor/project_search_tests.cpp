#include <catch2/catch_test_macros.hpp>

#include "user/editor/project_search.h"

#include <map>
#include <string>

using namespace FeatherOS::Editor;

namespace
{

struct Tree
{
    std::map<std::string, std::string> files;
    std::map<std::string, std::vector<DirEntry>> folders;

    void Add(const std::string& folder, const std::string& name, const std::string& text)
    {
        folders[folder].push_back({name, false});
        files[folder + "/" + name] = text;
    }

    void Folder(const std::string& folder, const std::string& name)
    {
        folders[folder].push_back({name, true});
        folders[folder + "/" + name];
    }

    ProjectSearch Search()
    {
        return ProjectSearch(
            [this](const std::string& path, std::vector<DirEntry>* entries)
            {
                const auto found = folders.find(path);
                if (found == folders.end())
                {
                    return false;
                }
                *entries = found->second;
                return true;
            },
            [this](const std::string& path, std::string* text)
            {
                const auto found = files.find(path);
                if (found == files.end())
                {
                    return false;
                }
                *text = found->second;
                return true;
            });
    }
};

void Run(ProjectSearch& search, size_t budget = 1 << 20)
{
    for (int step = 0; step < 10000 && search.Step(budget); ++step)
    {
    }
}

} // namespace

TEST_CASE("project search: hits carry path, line, column and the trimmed line", "[editor][search]")
{
    Tree tree;
    tree.folders["/p"];
    tree.Add("/p", "a.c", "int x;\n    return needle(1);\nneedle\n");
    tree.Add("/p", "b.txt", "nothing\n");
    ProjectSearch search = tree.Search();
    search.Start("/p", "needle", {});
    CHECK(search.Active());
    Run(search);
    CHECK_FALSE(search.Active());
    REQUIRE(search.Hits().size() == 2);
    CHECK(search.Hits()[0].path == "/p/a.c");
    CHECK(search.Hits()[0].line == 2);
    CHECK(search.Hits()[0].column == 12);
    CHECK(search.Hits()[0].text == "return needle(1);");
    CHECK(search.Hits()[1].line == 3);
    CHECK(search.Hits()[1].column == 1);
    CHECK(search.FilesScanned() == 2);
}

TEST_CASE("project search: .git, build, binary and large files are skipped", "[editor][search]")
{
    Tree tree;
    tree.folders["/p"];
    tree.Folder("/p", ".git");
    tree.Folder("/p", "build");
    tree.Folder("/p", "src");
    tree.Add("/p/.git", "config", "needle\n");
    tree.Add("/p/build", "out.txt", "needle\n");
    tree.Add("/p/src", "x.c", "needle\n");
    tree.Add("/p", "blob.bin", std::string("needle\0needle", 13));
    tree.Add("/p", "big.txt", std::string(ProjectSearch::FileLimit + 1, 'a') + "needle");
    ProjectSearch search = tree.Search();
    search.Start("/p", "needle", {});
    Run(search);
    REQUIRE(search.Hits().size() == 1);
    CHECK(search.Hits()[0].path == "/p/src/x.c");
}

TEST_CASE("project search: options, slices and cancel", "[editor][search]")
{
    Tree tree;
    tree.folders["/p"];
    for (int i = 0; i < 20; ++i)
    {
        tree.Add("/p", "f" + std::to_string(100 + i) + ".txt", "Word words word\n");
    }
    ProjectSearch search = tree.Search();
    SearchOptions options;
    options.match_case = true;
    options.whole_word = true;
    search.Start("/p", "word", options);
    Run(search, 1);
    CHECK(search.Hits().size() == 20);

    search.Start("/p", "word", {});
    CHECK(search.Step(16));
    CHECK(search.Active());
    CHECK(search.Hits().size() < 20);
    search.Cancel();
    CHECK_FALSE(search.Active());
    CHECK_FALSE(search.Step(1 << 20));

    search.Start("/p", "", {});
    CHECK_FALSE(search.Active());
}

TEST_CASE("project search: the hit count is capped", "[editor][search]")
{
    Tree tree;
    tree.folders["/p"];
    std::string text;
    for (int i = 0; i < 100; ++i)
    {
        text += "x\n";
    }
    for (int i = 0; i < 20; ++i)
    {
        tree.Add("/p", "f" + std::to_string(100 + i) + ".txt", text);
    }
    ProjectSearch search = tree.Search();
    search.Start("/p", "x", {});
    Run(search);
    CHECK(search.Hits().size() == 1000 - 0);
    CHECK(search.Truncated());
}
