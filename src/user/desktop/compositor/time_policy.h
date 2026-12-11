#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_TIME_POLICY_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_TIME_POLICY_H

#include "user/desktop/wire/messages.h"

#include <stdint.h>

namespace FeatherOS::Desktop
{

// Compositor time exists only where FEATHEROS_TEST_BUILD was defined
// (docs/design/compositor-time.md 7); these two answers are the whole of that switch for the
// protocol, so a build without it can be tested apart from the server.
bool TimeEnabled();

// Whether a connection that holds `roles` may send Wait or Advance. False for every other opcode.
bool TimeRequestPermitted(Wire::Opcode opcode, uint32_t roles);

// Whether a connection that holds `roles` may send InjectKey or InjectPointer
// (docs/design/screenshot.md I11). False for every other opcode.
bool InjectPermitted(Wire::Opcode opcode, uint32_t roles);

} // namespace FeatherOS::Desktop

#endif
