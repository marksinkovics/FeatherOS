#include "check.h"
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

TEST_MAIN("filesystem_basic")
{
    fs::path p = "/tmp/cxx_fs_dir";
    fs::remove_all(p);
    CHECK(fs::create_directories(p / "sub"));
    CHECK(fs::exists(p) && fs::is_directory(p));
    {
        std::ofstream f(p / "a.txt");
        f << "12345";
    }
    CHECK(fs::file_size(p / "a.txt") == 5);
    CHECK((p / "a.txt").extension() == ".txt");
    CHECK((p / "a.txt").stem() == "a");
    CHECK((p / "a.txt").filename() == "a.txt");
    CHECK(p.parent_path() == "/tmp");
    int n = 0;
    for (const auto &e : fs::directory_iterator(p))
        n += e.is_regular_file() ? 10 : 1;
    CHECK(n == 11);
    fs::rename(p / "a.txt", p / "b.txt");
    CHECK(fs::exists(p / "b.txt") && !fs::exists(p / "a.txt"));
    CHECK(fs::remove_all(p) >= 3);
    CHECK(!fs::exists(p));
}
