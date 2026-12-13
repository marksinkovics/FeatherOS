#ifndef FEATHEROS_USER_DESKTOP_SESSION_CONTROL_READER_H
#define FEATHEROS_USER_DESKTOP_SESSION_CONTROL_READER_H

#include "user/desktop/session/control.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Session
{

// The compositor's side of the control channel, as one round of its loop reads it (design 1.2,
// "Order"): everything `desktop` has sent, so that a grant is in the table before the first
// request of the process it names is looked at. A reader that stopped at a fixed number of bytes
// would leave a grant behind a long queue of other messages, and the process would be refused for
// a role it holds.
class ControlSource
{
public:
    virtual ~ControlSource() = default;
    // Bytes read, 0 for none now, negative for an end or a failure.
    virtual int64_t Read(uint8_t* buffer, size_t capacity) = 0;
};

class ControlSink
{
public:
    virtual ~ControlSink() = default;
    virtual void OnGrant(const Grant& grant) = 0;
    virtual void OnRevoke(uint64_t process) = 0;
    virtual void OnAppEnded(uint64_t process, uint32_t status) = 0;
    virtual void OnEndClients() = 0;
    virtual void OnQuit() = 0;
    virtual void OnSetSession(const SetSession& session)
    {
        (void)session;
    }
    virtual void OnEndCancelled(uint64_t process)
    {
        (void)process;
    }
    virtual void OnDeliver(const Deliver& deliver)
    {
        (void)deliver;
    }
    virtual void OnPing(uint32_t serial)
    {
        (void)serial;
    }
};

enum class DrainResult : uint8_t
{
    Idle, // nothing more now
    Lost, // the channel ended: what was read before it has been handled
    Bad,  // a message that is not valid
};

// More than `desktop` can have queued (16 KiB) and the kernel can hold unread, so that a round
// ends at the channel's end and not at this number.
constexpr size_t MaxDrainBytes = 1U << 20;

class ControlReader
{
public:
    ControlReader();

    DrainResult Drain(ControlSource& source, ControlSink& sink, size_t limit = MaxDrainBytes);

private:
    ControlDecoder m_decoder;
};

} // namespace FeatherOS::Desktop::Session

#endif
