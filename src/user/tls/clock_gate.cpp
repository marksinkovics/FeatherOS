#include "user/tls/tls_client.h"

namespace FeatherOS::User::Tls
{

bool ClockIsPlausible(time_t now)
{
    return now >= EarliestPlausibleTime;
}

} // namespace FeatherOS::User::Tls
