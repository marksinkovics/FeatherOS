#include "check.h"
#include <iostream>
#include <sstream>
#include <string>

struct Pt
{
    int x, y;
};
std::ostream &operator<<(std::ostream &o, const Pt &p)
{
    return o << '(' << p.x << ',' << p.y << ')';
}
std::istream &operator>>(std::istream &i, Pt &p)
{
    char c;
    return i >> c >> p.x >> c >> p.y >> c;
}

TEST_MAIN("ostream_user_type")
{
    std::ostringstream o;
    o << Pt{1, 2} << " " << std::string("s") << " " << (const void *)nullptr << " " << std::boolalpha << false;
    CHECK(o.str() == "(1,2) s 0 false");
    std::istringstream i("(3,4)");
    Pt p{};
    i >> p;
    CHECK(p.x == 3 && p.y == 4);
}
