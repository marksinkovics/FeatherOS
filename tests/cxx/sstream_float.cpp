#include "check.h"
#include <iomanip>
#include <sstream>

TEST_MAIN("sstream_float")
{
    std::ostringstream o;
    o << 3.14159;
    CHECK(o.str() == "3.14159");
    o.str("");
    o << std::fixed << std::setprecision(2) << 2.0 / 3.0;
    CHECK(o.str() == "0.67");
    o.str("");
    o << std::scientific << std::setprecision(3) << 12345.678;
    CHECK(o.str() == "1.235e+04");
    o.str("");
    o << std::setw(6) << std::setfill('0') << 42;
    CHECK(o.str() == "000042");
    o.str("");
    o << std::hex << 255 << ' ' << std::oct << 8 << ' ' << std::dec << 10;
    CHECK(o.str() == "ff 10 10");
    o.str("");
    o << std::setfill(' ') << std::left << std::setw(5) << "ab" << '|';
    CHECK(o.str() == "ab   |");
    o.str("");
    o << std::defaultfloat << std::setprecision(6) << 1.5f << ' ' << 100.0 << ' ' << 1e10 << ' ' << 0.1;
    CHECK(o.str() == "1.5 100 1e+10 0.1");
    o.str("");
    o << std::showpos << 5 << std::noshowpos << ' ' << std::boolalpha << true;
    CHECK(o.str() == "+5 true");
}
