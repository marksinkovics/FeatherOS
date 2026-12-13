#ifndef FEATHEROS_USER_ZONE_LIST_H
#define FEATHEROS_USER_ZONE_LIST_H

#include <stddef.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::User::Zones
{

constexpr char Directory[] = "/system/zoneinfo";

// The names of the zone files under `directory`, sorted; empty when its list cannot be read.
std::vector<std::string> ShippedZones(const char* directory = Directory);

// The first `limit` names holding `query`, ASCII case ignored and a space matching `_`; `total`
// gets the count of all that do. An empty query matches nothing.
std::vector<std::string> MatchZones(const std::vector<std::string>& names, std::string_view query,
                                    size_t limit, size_t* total);

} // namespace FeatherOS::User::Zones

#endif
