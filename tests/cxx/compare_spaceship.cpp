#include "check.h"
#include <compare>
#include <string>

struct Ver
{
    int major, minor;
    auto operator<=>(const Ver &) const = default;
};

TEST_MAIN("compare_spaceship")
{
    CHECK((Ver{1, 2} < Ver{1, 3}));
    CHECK((Ver{2, 0} > Ver{1, 9}));
    CHECK(((std::string("a") <=> std::string("b")) < 0));
    CHECK((1.0 <=> 2.0) == std::partial_ordering::less);
}
