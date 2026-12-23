#include "check.h"
#include <deque>
#include <queue>
#include <stack>
#include <vector>

TEST_MAIN("deque_queue")
{
    std::deque<int> d;
    d.push_back(1);
    d.push_front(0);
    d.push_back(2);
    CHECK(d.size() == 3 && d[0] == 0 && d.back() == 2);
    std::queue<int> q;
    q.push(1);
    q.push(2);
    q.pop();
    CHECK(q.front() == 2);
    std::stack<int> s;
    s.push(4);
    CHECK(s.top() == 4);
    std::priority_queue<int> pq;
    for (int x : {3, 9, 1})
        pq.push(x);
    CHECK(pq.top() == 9);
    std::priority_queue<int, std::vector<int>, std::greater<int>> mn;
    mn.push(5);
    mn.push(2);
    CHECK(mn.top() == 2);
}
