#include "check.h"
#include <cstdint>
#include <limits>
#include <type_traits>

TEST_MAIN("limits_traits")
{
    CHECK(std::numeric_limits<int>::max() == 2147483647);
    CHECK(std::numeric_limits<uint8_t>::max() == 255);
    CHECK(std::numeric_limits<double>::epsilon() < 1e-15);
    CHECK(std::numeric_limits<float>::has_infinity);
    static_assert(std::is_same_v<std::remove_reference_t<int &>, int>);
    static_assert(std::is_integral_v<long>);
    static_assert(std::is_trivially_copyable_v<int>);
    static_assert(std::is_convertible_v<int, double>);
    static_assert(std::is_invocable_v<int (*)(int), int>);
    CHECK(sizeof(std::common_type_t<int, long>) == 8);
}
