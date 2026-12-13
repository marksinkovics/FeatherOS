#include "user/zone_list.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>

namespace Zones = FeatherOS::User::Zones;

TEST_CASE("zone list: the shipped names are found and searched", "[settings][tz]")
{
    const auto names = Zones::ShippedZones(FEATHEROS_ZONEINFO_DIRECTORY);
    CHECK(names.size() == 419);
    CHECK(std::is_sorted(names.begin(), names.end()));
    size_t total = 0;
    CHECK(Zones::MatchZones(names, "new york", 8, &total) ==
          std::vector<std::string>{"America/New_York"});
    CHECK(Zones::MatchZones(names, "europe", 8, &total).size() == 8);
    CHECK(total > 8);
    CHECK(Zones::MatchZones(names, "", 8, &total).empty());
    CHECK(total == 0);
}
