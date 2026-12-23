#include "check.h"
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

TEST_MAIN("container_move")
{
    std::vector<std::unique_ptr<int>> v;
    v.push_back(std::make_unique<int>(5));
    auto w = std::move(v);
    CHECK(v.empty() && *w[0] == 5);
    std::map<int, std::string> m{{1, "a"}};
    auto n = m.extract(1);
    CHECK(n.mapped() == "a" && m.empty());
    std::string s(100, 'x');
    std::string t = std::move(s);
    CHECK(t.size() == 100);
    std::vector<std::string> names;
    names.emplace_back("abc");
    names.insert(names.begin(), "z");
    CHECK(names[0] == "z");
    names.shrink_to_fit();
    names.reserve(100);
    CHECK(names.capacity() >= 100);
    std::vector<int> big(100000, 1);
    CHECK(big.size() == 100000);
}
