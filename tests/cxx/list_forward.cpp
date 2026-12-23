#include "check.h"
#include <forward_list>
#include <list>

TEST_MAIN("list_forward")
{
    std::list<int> l{3, 1, 2};
    l.push_front(0);
    l.push_back(4);
    l.sort();
    CHECK(l.front() == 0 && l.back() == 4);
    l.remove(2);
    CHECK(l.size() == 4);
    l.reverse();
    CHECK(l.front() == 4);
    std::forward_list<int> f{3, 1, 2};
    f.push_front(9);
    f.sort();
    CHECK(f.front() == 1);
    f.remove(9);
    int n = 0;
    for (int x : f)
        n += x;
    CHECK(n == 6);
}
