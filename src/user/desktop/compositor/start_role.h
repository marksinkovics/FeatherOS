#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_START_ROLE_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_START_ROLE_H

#include "user/desktop/session/control.h"

#include <stdint.h>

namespace FeatherOS::Desktop
{

// What `--start-role NAME "program"` gives the program the compositor itself starts: the grant is
// made for that process only, by its id, never for a connection's own claim.
struct StartRole
{
    uint32_t roles;
    const char* app_id;
};

// "shell" and "assistive" always; "tester" (Assistive and Tester together, for `uitest`) only
// where FEATHEROS_TEST_BUILD was defined (docs/design/compositor-time.md 7).
bool ParseStartRole(const char* name, StartRole* role);

Session::Grant StartGrant(uint64_t process, const StartRole& role);

} // namespace FeatherOS::Desktop

#endif
