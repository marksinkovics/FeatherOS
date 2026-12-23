#include "check.h"
#include <sstream>
#include <string>

TEST_MAIN("sstream_basic")
{
    std::ostringstream out;
    out << "x=" << 42 << ' ' << 'c' << ' ' << true << ' ' << 7u << ' ' << -3L;
    CHECK(out.str() == "x=42 c 1 7 -3");
    std::istringstream in("12 hello 3.5");
    int a;
    std::string w;
    double d;
    in >> a >> w >> d;
    CHECK(a == 12 && w == "hello" && d == 3.5);
    std::istringstream lines("one\ntwo\n");
    std::string line;
    int n = 0;
    while (std::getline(lines, line))
        n++;
    CHECK(n == 2);
    std::stringstream ss;
    ss << "abc";
    std::string r;
    ss >> r;
    CHECK(r == "abc");
}
