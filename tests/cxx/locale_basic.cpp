#include "check.h"
#include <clocale>
#include <locale>
#include <sstream>

TEST_MAIN("locale_basic")
{
    std::locale loc = std::locale::classic();
    CHECK(std::isalpha('a', loc) && std::isdigit('5', loc) && !std::isspace('x', loc));
    CHECK(std::toupper('q', loc) == 'Q');
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << 1234567;
    CHECK(o.str() == "1234567");
    CHECK(std::locale().name() == "C");
}
