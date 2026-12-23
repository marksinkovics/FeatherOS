#include "check.h"
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>

struct P
{
    int x, y;
    bool operator==(const P &o) const { return x == o.x && y == o.y; }
};
template <>
struct std::hash<P>
{
    size_t operator()(const P &p) const { return std::hash<int>()(p.x) * 31 + std::hash<int>()(p.y); }
};

TEST_MAIN("hash_custom")
{
    std::unordered_set<P> s;
    s.insert({1, 2});
    s.insert({1, 2});
    s.insert({2, 1});
    CHECK(s.size() == 2);
    std::unordered_map<std::string, std::unordered_map<int, int>> nested;
    nested["a"][1] = 2;
    CHECK(nested["a"].at(1) == 2);
}
