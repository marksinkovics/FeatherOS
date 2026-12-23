#include "check.h"
#include <fstream>
#include <string>

TEST_MAIN("fstream_basic")
{
    const char *path = "/tmp/cxx_fstream.txt";
    {
        std::ofstream out(path);
        CHECK(out.is_open());
        out << "alpha\nbeta " << 7 << "\n";
    }
    std::ifstream in(path);
    CHECK(in.is_open());
    std::string a, b;
    int n = 0;
    std::getline(in, a);
    in >> b >> n;
    CHECK(a == "alpha" && b == "beta" && n == 7);
    in.close();
    std::ofstream app(path, std::ios::app);
    app << "tail\n";
    app.close();
    std::ifstream again(path, std::ios::binary);
    std::string all((std::istreambuf_iterator<char>(again)), std::istreambuf_iterator<char>());
    CHECK(all == "alpha\nbeta 7\ntail\n");
    std::ifstream missing("/tmp/cxx_does_not_exist");
    CHECK(!missing.is_open());
    remove(path);
}
