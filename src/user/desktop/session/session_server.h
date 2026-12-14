#ifndef FEATHEROS_USER_DESKTOP_SESSION_SESSION_SERVER_H
#define FEATHEROS_USER_DESKTOP_SESSION_SESSION_SERVER_H

#include "user/desktop/session/launch_plan.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/session/removable.h"
#include "user/desktop/session/session_wire.h"
#include "user/desktop/session/supervisor.h"
#include "user/syscall_abi.h"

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
    // The connection ends with no answer.
    bool disconnect = false;
};

class SessionBackend
{
public:
    SessionBackend() = default;
    SessionBackend(const SessionBackend&) = delete;
    SessionBackend& operator=(const SessionBackend&) = delete;
    virtual ~SessionBackend() = default;

    virtual uint32_t RolesOf(uint64_t process) = 0;
    // Whether a peer of this uid may ask for a Launch.
    virtual bool AdmitsUser(uint32_t uid) = 0;
    // extras holds what the request carried; its descriptors are the server's, borrowed for the
    // call.
    virtual SessionReply Launch(const Session::Launch& request, uint32_t asker_roles, int64_t now,
                                const LaunchExtras& extras) = 0;
    virtual SessionReply EndSession(uint32_t kind, int64_t now) = 0;
    // docs/design/folder-grants.md 6; asker is the peer's process.
    virtual SessionReply ChangeGrant(const GrantChange& change, uint32_t asker_roles,
                                     uint64_t asker) = 0;
    // `peer` is what the kernel attested at accept, never anything the request says.
    virtual SessionReply Removable(const Session::Removable& request,
                                   const RemovablePeer& peer) = 0;
};

class SessionServer
{
public:
    explicit SessionServer(SessionBackend& backend);

    // A peer whose uid is not given is admitted to nothing that depends on it; one without
    // attested credentials (`removable.valid`) to no removable disk.
    int Open(uint64_t peer_process, int64_t now, uint32_t peer_uid = User::KeepId,
             const RemovablePeer& removable = RemovablePeer());
    void Close(int slot);
    size_t Count() const;

    bool WantsRead(int slot) const;
    // A descriptor that came with the read belongs to the frame at its first byte (M44 I2): one at
    // most, only between frames, and only for a LaunchDocument. Each one passed is, exactly once,
    // closed here or handed to the backend for the length of its call.
    void Received(int slot, const uint8_t* bytes, size_t count, int64_t now,
                  const int* descriptors = nullptr, size_t descriptor_count = 0);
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
        uint32_t uid = User::KeepId;
        bool shell = false;
        RemovablePeer removable;
        int64_t deadline = 0;
        SessionDecoder decoder{SessionDirection::Requests};
        SessionRequest request;
        SessionOp op = SessionOp::Launch;
        bool seen = false;
        int pending = -1;
        int documents[MaxDocuments] = {-1, -1, -1, -1, -1, -1, -1, -1};
        char names[MaxDocuments][DocumentNameLength] = {};
        uint8_t reply[MaxFrameSize] = {};
        size_t reply_size = 0;
        size_t reply_sent = 0;
    };

    void Handle(Slot& slot, int64_t now);
    static void End(Slot& slot);
    static void ReleaseDescriptors(Slot& slot);
    void Answer(Slot& slot, const SessionReply& reply, int64_t now);

    SessionBackend& m_backend;
    Slot m_slots[MaxSessionConnections];
};

// Only the Shell's launches are the user's (D9, I23), and its launches have a rate limit of their
// own, so a program that floods cannot use up the Shell's.
class DesktopBackend final : public SessionBackend
{
public:
    DesktopBackend(const Registry& registry, Supervisor& supervisor,
                   RemovableHost* removable = nullptr);

    uint32_t RolesOf(uint64_t process) override;
    bool AdmitsUser(uint32_t uid) override;
    SessionReply Launch(const Session::Launch& request, uint32_t asker_roles, int64_t now,
                        const LaunchExtras& extras = LaunchExtras()) override;
    SessionReply EndSession(uint32_t kind, int64_t now) override;
    SessionReply ChangeGrant(const GrantChange& change, uint32_t asker_roles,
                             uint64_t asker) override;
    SessionReply Removable(const Session::Removable& request, const RemovablePeer& peer) override;

private:
    struct Ring
    {
        int64_t times[LaunchesPerWindow] = {};
        size_t count = 0;
    };

    static bool Spend(Ring& ring, int64_t now);

    const Registry& m_registry;
    Supervisor& m_supervisor;
    RemovableHost* m_removable;
    Ring m_shell_launches;
    Ring m_other_launches;
};

} // namespace FeatherOS::Desktop::Session

#endif
