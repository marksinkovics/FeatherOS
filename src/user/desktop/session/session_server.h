#ifndef FEATHEROS_USER_DESKTOP_SESSION_SESSION_SERVER_H
#define FEATHEROS_USER_DESKTOP_SESSION_SESSION_SERVER_H

#include "user/desktop/session/launch_plan.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/session/session_wire.h"
#include "user/desktop/session/supervisor.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Session
{

// `feather-session`'s server side (design 1.2), pure: no descriptor, no clock. Every connection is
// from an untrusted program, so each is bounded in number, in bytes (one frame being decoded, one
// Result of 20 bytes queued) and in time, and nothing here waits for one.
constexpr size_t MaxSessionConnections = 16;
constexpr size_t ShellReservedConnections = 2;
constexpr int64_t SessionRequestMs = 2000;
constexpr int64_t SessionReplyMs = 2000;
constexpr size_t LaunchesPerWindow = 8;
constexpr int64_t LaunchWindowMs = 1000;

struct SessionReply
{
    uint32_t status = 0; // LaunchStatus
    uint64_t process = 0;
};

class SessionBackend
{
public:
    SessionBackend() = default;
    SessionBackend(const SessionBackend&) = delete;
    SessionBackend& operator=(const SessionBackend&) = delete;
    virtual ~SessionBackend() = default;

    virtual uint32_t RolesOf(uint64_t process) = 0;
    virtual SessionReply Launch(const Session::Launch& request, uint32_t asker_roles,
                                int64_t now) = 0;
    virtual SessionReply EndSession(uint32_t kind, int64_t now) = 0;
};

class SessionServer
{
public:
    explicit SessionServer(SessionBackend& backend);

    int Open(uint64_t peer_process, int64_t now);
    void Close(int slot);
    size_t Count() const;

    bool WantsRead(int slot) const;
    void Received(int slot, const uint8_t* bytes, size_t count, int64_t now);
    void Fail(int slot);

    bool WantsWrite(int slot) const;
    const uint8_t* Pending(int slot, size_t* count) const;
    void Written(int slot, size_t count);

    bool Finished(int slot) const;
    void Expire(int64_t now);
    int64_t NextDeadline() const;

    bool IsOpen(int slot) const;

private:
    enum class State : uint8_t
    {
        Free,
        Reading,
        Writing,
        Done,
    };

    struct Slot
    {
        State state = State::Free;
        uint64_t peer = 0;
        bool shell = false;
        int64_t deadline = 0;
        SessionDecoder decoder{SessionDirection::Requests};
        SessionRequest request;
        SessionOp op = SessionOp::Launch;
        bool seen = false;
        uint8_t reply[MaxFrameSize] = {};
        size_t reply_size = 0;
        size_t reply_sent = 0;
    };

    void Handle(Slot& slot, int64_t now);
    void Answer(Slot& slot, const SessionReply& reply, int64_t now);

    SessionBackend& m_backend;
    Slot m_slots[MaxSessionConnections];
};

// Only the Shell's launches are the user's (D9, I23), and its launches have a rate limit of their
// own, so a program that floods cannot use up the Shell's.
class DesktopBackend final : public SessionBackend
{
public:
    DesktopBackend(const Registry& registry, Supervisor& supervisor);

    uint32_t RolesOf(uint64_t process) override;
    SessionReply Launch(const Session::Launch& request, uint32_t asker_roles, int64_t now) override;
    SessionReply EndSession(uint32_t kind, int64_t now) override;

private:
    struct Ring
    {
        int64_t times[LaunchesPerWindow] = {};
        size_t count = 0;
    };

    static bool Spend(Ring& ring, int64_t now);

    const Registry& m_registry;
    Supervisor& m_supervisor;
    Ring m_shell_launches;
    Ring m_other_launches;
};

} // namespace FeatherOS::Desktop::Session

#endif
