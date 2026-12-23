#include "check.h"
#include <iostream>
#include <sstream>
#include <streambuf>

struct CountBuf : std::streambuf
{
    int n = 0;
    int_type overflow(int_type c) override
    {
        if (c != traits_type::eof())
            n++;
        return c;
    }
};

TEST_MAIN("streambuf_custom")
{
    CountBuf cb;
    std::ostream o(&cb);
    o << "hello" << 12;
    CHECK(cb.n == 7);
    std::stringbuf sb("abc");
    std::istream i(&sb);
    CHECK(i.get() == 'a' && i.peek() == 'b');
    i.seekg(0);
    char buf[4] = {};
    i.read(buf, 3);
    CHECK(i.gcount() == 3);
}
