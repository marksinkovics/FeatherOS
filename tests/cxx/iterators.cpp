#include "check.h"
#include <iterator>
#include <list>
#include <sstream>
#include <vector>

TEST_MAIN("iterators")
{
    std::vector<int> v{1, 2, 3};
    std::vector<int> out;
    std::copy(v.begin(), v.end(), std::back_inserter(out));
    CHECK(out.size() == 3);
    CHECK(std::distance(v.begin(), v.end()) == 3);
    auto it = v.begin();
    std::advance(it, 2);
    CHECK(*it == 3);
    CHECK(*std::next(v.begin()) == 2 && *std::prev(v.end()) == 3);
    std::list<int> l(v.rbegin(), v.rend());
    CHECK(l.front() == 3);
    std::ostringstream o;
    std::copy(v.begin(), v.end(), std::ostream_iterator<int>(o, ","));
    CHECK(o.str() == "1,2,3,");
    std::istringstream in("4 5 6");
    std::vector<int> r((std::istream_iterator<int>(in)), std::istream_iterator<int>());
    CHECK(r.size() == 3 && r[2] == 6);
}
