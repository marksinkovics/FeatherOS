#include "check.h"
#include <optional>
#include <string>
#include <variant>

TEST_MAIN("variant_optional")
{
    std::variant<int, std::string, double> v = 5;
    CHECK(std::holds_alternative<int>(v) && std::get<int>(v) == 5);
    v = std::string("hi");
    CHECK(v.index() == 1);
    int seen = 0;
    std::visit([&](auto &&x) { seen = sizeof(x) > 0; }, v);
    CHECK(seen == 1);
    std::optional<int> o;
    CHECK(!o && o.value_or(7) == 7);
    o = 3;
    CHECK(*o == 3 && o.has_value());
    o.reset();
    CHECK(!o);
    std::optional<std::string> s = "x";
    CHECK(s->size() == 1);
}
