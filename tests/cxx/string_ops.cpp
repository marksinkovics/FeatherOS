#include "check.h"
#include <string>
#include <string_view>

TEST_MAIN("string_ops")
{
    std::string s = "hello world";
    CHECK(s.find("world") == 6);
    CHECK(s.substr(0, 5) == "hello");
    s += '!';
    CHECK(s.back() == '!');
    s.replace(0, 5, "HELLO");
    CHECK(s == "HELLO world!");
    CHECK(s.rfind('o') == 7);
    CHECK(std::stoi("123") + 1 == 124);
    CHECK(std::stod("2.5") == 2.5);
    CHECK(std::to_string(42) == "42");
    CHECK(s.compare("A") > 0);
    std::string_view sv = s;
    CHECK(sv.substr(6, 5) == "world");
    CHECK(sv.starts_with("HELLO"));
    CHECK(sv.find_first_of("w") == 6);
    std::string t(3, 'x');
    t.insert(1, "--");
    CHECK(t == "x--xx");
    t.erase(0, 1);
    CHECK(t == "--xx");
    CHECK(std::stol("-77") == -77);
    CHECK(std::stoull("18446744073709551615") == 18446744073709551615ull);
    std::string u = "a,b,c";
    CHECK(u.find_first_not_of("abc") == 1);
    CHECK(std::hash<std::string>()("a") == std::hash<std::string>()("a"));
}
