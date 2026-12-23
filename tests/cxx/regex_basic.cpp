#include "check.h"
#include <regex>
#include <string>

TEST_MAIN("regex_basic")
{
    std::regex re("([a-z]+)@([a-z]+)\\.com");
    std::smatch m;
    std::string s = "mail bob@example.com now";
    CHECK(std::regex_search(s, m, re));
    CHECK(m[1] == "bob" && m[2] == "example");
    CHECK(std::regex_match("abc123", std::regex("[a-z]+[0-9]+")));
    CHECK(std::regex_replace("a-b-c", std::regex("-"), "+") == "a+b+c");
    int n = 0;
    std::string t = "1 22 333";
    const std::regex digits("[0-9]+");
    for (auto it = std::sregex_iterator(t.begin(), t.end(), digits); it != std::sregex_iterator();
         ++it)
        n++;
    CHECK(n == 3);
}
