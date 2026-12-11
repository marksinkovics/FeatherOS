#include "user/desktop/compositor/time_policy.h"

#include "user/desktop/session/control.h"

namespace FeatherOS::Desktop
{

bool TimeEnabled()
{
#if FEATHEROS_TEST_BUILD
    return true;
#else
    return false;
#endif
}

bool TimeRequestPermitted(Wire::Opcode opcode, uint32_t roles)
{
#if FEATHEROS_TEST_BUILD
    switch (opcode)
    {
    case Wire::Opcode::Wait:
        return true;
    case Wire::Opcode::Advance:
        return (roles & Session::RoleTester) != 0;
    default:
        return false;
    }
#else
    (void)opcode;
    (void)roles;
    return false;
#endif
}

bool InjectPermitted(Wire::Opcode opcode, uint32_t roles)
{
#if FEATHEROS_TEST_BUILD
    return (opcode == Wire::Opcode::InjectKey || opcode == Wire::Opcode::InjectPointer) &&
           (roles & Session::RoleTester) != 0;
#else
    (void)opcode;
    (void)roles;
    return false;
#endif
}

} // namespace FeatherOS::Desktop
