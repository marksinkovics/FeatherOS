#include "user/desktop/session/lock.h"

namespace FeatherOS::Desktop::Session
{

LockVerdict JudgeLockSurface(const LockPeer& peer)
{
    if (!peer.valid)
    {
        return LockVerdict::Refused;
    }
    if (peer.set_id)
    {
        return LockVerdict::Disconnect;
    }
    const bool greeter = peer.user == GreeterUser && peer.real_user == GreeterUser;
    return greeter && !peer.service ? LockVerdict::Allowed : LockVerdict::Refused;
}

} // namespace FeatherOS::Desktop::Session
