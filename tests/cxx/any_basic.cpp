#include "check.h"
#include <any>
#include <string>

TEST_MAIN("any_basic")
{
    std::any a = 5;
    CHECK(a.has_value() && std::any_cast<int>(a) == 5);
    a = std::string("text");
    CHECK(std::any_cast<std::string>(a) == "text");
    CHECK(std::any_cast<int>(&a) == nullptr);
    a.reset();
    CHECK(!a.has_value());
}
