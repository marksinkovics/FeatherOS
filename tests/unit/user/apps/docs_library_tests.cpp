#include <catch2/catch_test_macros.hpp>

#include "user/apps/docs/library.h"
#include "user/apps/docs/samples.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <map>
#include <string>

using namespace FeatherOS::DocsApp;

namespace
{

struct Files
{
    std::map<std::string, std::string> files;
    int reads = 0;

    Library Make()
    {
        return Library(
            [this](const std::string& path, std::string* bytes)
            {
                ++reads;
                const auto found = files.find(path);
                if (found == files.end())
                {
                    return false;
                }
                *bytes = found->second;
                return true;
            },
            "/doc");
    }
};

Files Book()
{
    Files disk;
    disk.files["/doc/sdk/index.txt"] =
        "title: SDK\n# A\none | One\ntwo | Two\n# B\nthree | Three | soon\n";
    disk.files["/doc/sdk/one.md"] = "title: One title\n\n## Heading\nhello world\n";
    disk.files["/doc/sdk/two.md"] = "no front matter, mentions swift\n";
    return disk;
}

} // namespace

TEST_CASE("docs library opens a book and reads articles once", "[docs]")
{
    Files disk = Book();
    Library library = disk.Make();
    REQUIRE(library.Open("sdk"));
    REQUIRE(library.GetIndex().title == "SDK");
    const Article* one = library.Get("one");
    REQUIRE(one != nullptr);
    REQUIRE(one->title == "One title");
    const int reads = disk.reads;
    REQUIRE(library.Get("one") == one);
    REQUIRE(disk.reads == reads);
    REQUIRE(library.Get("two")->title == "Two");
    REQUIRE(library.Get("three") == nullptr);
    REQUIRE_FALSE(library.Written("three"));
    REQUIRE(library.Get("absent") == nullptr);
}

TEST_CASE("docs library refuses a missing book or a bad name", "[docs]")
{
    Files disk = Book();
    Library library = disk.Make();
    REQUIRE_FALSE(library.Open("nope"));
    REQUIRE_FALSE(library.Open("../sdk"));
    REQUIRE(library.GetIndex().TopicCount() == 0);
}

TEST_CASE("docs library search", "[docs]")
{
    Files disk = Book();
    Library library = disk.Make();
    REQUIRE(library.Open("sdk"));
    REQUIRE(library.Search("").size() == 3);
    REQUIRE(library.Search("heading") == std::vector<std::string>{"one"});
    REQUIRE(library.Search("SWIFT") == std::vector<std::string>{"two"});
    REQUIRE(library.Search("thr") == std::vector<std::string>{"three"});
    REQUIRE(library.Search("zzz").empty());
}

TEST_CASE("docs sample copy", "[docs]")
{
    char pattern[] = "/tmp/docs-sample-XXXXXX";
    REQUIRE(mkdtemp(pattern) != nullptr);
    const std::string root = pattern;
    const std::string shipped = root + "/shipped";
    const std::string work = root + "/work";
    mkdir(shipped.c_str(), 0755);
    mkdir(work.c_str(), 0755);
    mkdir((shipped + "/demo").c_str(), 0755);
    mkdir((shipped + "/demo/src").c_str(), 0755);
    std::ofstream(shipped + "/demo/build.ninja") << "rule x\n";
    std::ofstream(shipped + "/demo/src/main.cpp") << "int main() {}\n";

    std::string error;
    REQUIRE(EnsureSample("demo", shipped, work, &error));
    std::ifstream copied(work + "/demo/src/main.cpp");
    std::string line;
    std::getline(copied, line);
    REQUIRE(line == "int main() {}");

    std::ofstream(work + "/demo/build.ninja") << "edited\n";
    REQUIRE(EnsureSample("demo", shipped, work, &error));
    std::ifstream kept(work + "/demo/build.ninja");
    std::getline(kept, line);
    REQUIRE(line == "edited");

    REQUIRE_FALSE(EnsureSample("missing", shipped, work, &error));
    REQUIRE_FALSE(error.empty());
    REQUIRE_FALSE(EnsureSample("../x", shipped, work, &error));
    REQUIRE_FALSE(EnsureSample("Bad Name", shipped, work, &error));

    const std::string command = "rm -rf " + root;
    REQUIRE(system(command.c_str()) == 0);
}
