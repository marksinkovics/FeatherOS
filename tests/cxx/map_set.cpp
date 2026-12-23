#include "check.h"
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>

TEST_MAIN("map_set")
{
    std::map<std::string, int> m;
    m["one"] = 1;
    m["two"] = 2;
    m.emplace("three", 3);
    CHECK(m.size() == 3 && m.at("two") == 2);
    CHECK(m.begin()->first == "one");
    CHECK(m.count("four") == 0);
    m.erase("one");
    CHECK(m.find("one") == m.end());
    std::set<int> s{4, 2, 8};
    s.insert(2);
    CHECK(s.size() == 3 && *s.begin() == 2);
    CHECK(s.lower_bound(3) != s.end() && *s.lower_bound(3) == 4);
    std::multimap<int, int> mm;
    mm.emplace(1, 1);
    mm.emplace(1, 2);
    CHECK(mm.count(1) == 2);
    std::unordered_map<std::string, int> um{{"a", 1}, {"b", 2}};
    um["c"] = 3;
    CHECK(um.size() == 3 && um["b"] == 2);
    std::unordered_set<int> us{1, 2, 3, 3};
    CHECK(us.size() == 3 && us.contains(2));
}
