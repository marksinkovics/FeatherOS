#include "check.h"
#include <array>
#include <span>
#include <vector>

TEST_MAIN("array_span")
{
    std::array<int, 4> a{1, 2, 3, 4};
    CHECK(a.size() == 4 && a.back() == 4);
    std::span<int> s(a);
    CHECK(s.size() == 4 && s.subspan(1, 2)[0] == 2);
    std::vector<int> v{5, 6};
    std::span<const int> cs(v);
    CHECK(cs.front() == 5);
    a.fill(0);
    CHECK(a[2] == 0);
}
