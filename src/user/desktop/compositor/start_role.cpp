#include "user/desktop/compositor/start_role.h"

#include <string.h>

namespace FeatherOS::Desktop
{

bool ParseStartRole(const char* name, StartRole* role)
{
    if (strcmp(name, "shell") == 0)
    {
        *role = {Session::RoleShell, "shell"};
        return true;
    }
    if (strcmp(name, "assistive") == 0)
    {
        *role = {Session::RoleAssistive, "reader"};
        return true;
    }
#if FEATHEROS_TEST_BUILD
    if (strcmp(name, "tester") == 0)
    {
        *role = {Session::RoleAssistive | Session::RoleTester, "uitest"};
        return true;
    }
#endif
    return false;
}

Session::Grant StartGrant(uint64_t process, const StartRole& role)
{
    Session::Grant grant = {};
    grant.process_low = static_cast<uint32_t>(process);
    grant.process_high = static_cast<uint32_t>(process >> 32);
    grant.roles = role.roles;
    grant.flags = Session::GrantByUser;
    strncpy(grant.app_id, role.app_id, Session::ControlAppIdLength - 1);
    return grant;
}

} // namespace FeatherOS::Desktop
