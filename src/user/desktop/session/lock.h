#ifndef FEATHEROS_USER_DESKTOP_SESSION_LOCK_H
#define FEATHEROS_USER_DESKTOP_SESSION_LOCK_H

#include "user/desktop/session/control.h"

#include <stdint.h>

namespace FeatherOS::Desktop::Session
{

struct LockPeer
{
    // False when the kernel gave no credentials, whatever the other fields say.
    bool valid = false;
    uint32_t user = 0;
    uint32_t real_user = 0;
    bool set_id = false; // CredentialSetId at accept
    bool service = false;
};

enum class LockVerdict : uint8_t
{
    Allowed,
    Refused,
    // The credentials of a set-id start say nothing about the program that now runs.
    Disconnect,
};

// Security I21, 5.10: only `_greeter` has the lock surface. Meant to be ANDed with the RoleLock
// grant by process, never to replace it.
LockVerdict JudgeLockSurface(const LockPeer& peer);

} // namespace FeatherOS::Desktop::Session

#endif
