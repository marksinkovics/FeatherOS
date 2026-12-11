#include "user/desktop/compositor/capture_policy.h"

#include "user/desktop/session/control.h"

namespace FeatherOS::Desktop
{

namespace
{

bool Tester(uint32_t roles)
{
#if FEATHEROS_TEST_BUILD
    return (roles & Session::RoleTester) != 0;
#else
    (void)roles;
    return false;
#endif
}

} // namespace

bool CapturePermitted(uint32_t roles, bool by_user)
{
    return Tester(roles) || ((roles & Session::RoleCapture) != 0 && by_user);
}

bool ShowFolderPermitted(uint32_t roles)
{
    return Tester(roles) || (roles & Session::RoleCapture) != 0;
}

bool CaptureRated(uint32_t roles)
{
    return !Tester(roles);
}

} // namespace FeatherOS::Desktop
