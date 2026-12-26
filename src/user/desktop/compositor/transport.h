#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_TRANSPORT_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_TRANSPORT_H

#include "user/desktop/compositor/server.h"
#include "user/syscall_abi.h"

#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

#include <map>
#include <vector>

namespace FeatherOS::Desktop
{

// The Server's Transport over local sockets and memory objects (M39 design 3, D4-D6). Everything
// is non-blocking; the loop polls the listener and the clients and calls AcceptPending and
// ReadClient for the ones that are ready.
//
// - Every descriptor a message brings is handed to the Server, which maps and closes it or closes
//   it; the transport closes the ones it cannot hand over (more than it has room for).
// - A client is read for at most MaxReadPerWake bytes per call (a read with a descriptor counts for
//   at least MinReadChargeWithDescriptor) and until its buffers have been mapped for
//   MaxMappedPerWake, so a flooding one cannot starve the loop, nor one that makes the server map
//   and unmap. What is left stays queued and the next poll reports it again.
// - Sends never raise SIGPIPE.
// Whether Force Quit may signal `process`: a positive process number that fits pid_t and is not
// the compositor's own (`self`). 0, -1 and the negative numbers name groups or everything to
// kill().
bool MayKill(int64_t process, int64_t self);

// Whether a getsockopt of the peer's credentials that returned `result` and filled `size` bytes of
// `credentials` says the peer holds Service (security S1b-2). Anything short of a whole answer is
// false, so a role never rests on a guess.
bool PeerHoldsService(int result, const User::PeerCredentials& credentials, socklen_t size);

// Whether the text of a /proc/<pid>/status says its process may not be ended by Force Quit now:
// the real, effective or saved uid is 0 or `_greeter`, or Rights holds Service. Text without a Uid
// and a Rights line is refused, so a process that cannot be read is never ended.
bool StatusRefusesForceQuit(const char* status);

// The PPid line of a /proc/<pid>/status, 0 when there is none.
uint64_t ParentFromStatus(const char* status);
// The parent of a live process from /proc, 0 when it cannot be read.
uint64_t ParentOfProcess(uint64_t process);

class SocketTransport final : public Transport
{
public:
    enum class ListenResult : uint8_t
    {
        Ok,
        InUse, // the name is taken: another compositor
        Failed,
    };

    struct Entry
    {
        ClientId id;
        int descriptor;
    };

    SocketTransport() = default;
    ~SocketTransport() override;

    // Called after each connection is taken and before the Server is asked about it, so that what
    // the Server's answer depends on (a grant that has just been written to the control channel)
    // is in before it is given.
    class AcceptHook
    {
    public:
        virtual ~AcceptHook() = default;
        virtual void BeforeAccept(int64_t now) = 0;
    };

    void BindServer(Server* server);
    void SetAcceptHook(AcceptHook* hook);
    // Whether Kill reports what it did (the compositor's --log); it prints nothing otherwise.
    void SetLog(bool log);

    // Listens on an abstract name (1 to 106 bytes). Nothing is left open on a failure.
    ListenResult Listen(const char* name);
    // Listens on a socket the caller made, bound and listening already.
    void Adopt(int listener);
    // Stops listening and frees the name; the clients stay.
    void CloseListener();
    // errno of the last failure of Listen.
    int Error() const;

    // -1 while accepting is paused or nothing listens, for poll.
    int ListenerDescriptor(int64_t now) const;
    // When a pause after a failed accept ends, -1 when not paused.
    int64_t ResumeAt(int64_t now) const;
    // Takes a bounded number of waiting connections and offers each to the Server. A failure other
    // than "nothing waiting" (no descriptors left, no memory) pauses accepting for a while, so
    // the loop does not spin on a listener that stays readable.
    void AcceptPending(int64_t now);

    // The clients that are open now, with their sockets, for building the poll set.
    void Clients(std::vector<Entry>* out) const;
    // Reads at most MaxReadPerWake bytes from the client and passes them on. End of file or an
    // error ends the client (Server::ClientGone).
    void ReadClient(ClientId client, int64_t now);

    int64_t Send(ClientId client, const uint8_t* bytes, size_t length) override;
    MapError Map(int descriptor, uint64_t bytes, bool writable, uint32_t** pixels) override;
    void Unmap(uint32_t* pixels, uint64_t bytes) override;
    void CloseDescriptor(int descriptor) override;
    void Disconnect(ClientId client) override;
    bool Kill(ClientId client) override;
    void ForceQuitRefused(ClientId client) override;

private:
    static constexpr size_t ReadChunk = 2048; // what the kernel hands over per read
    static constexpr size_t MaxRights = 8;    // descriptors per message
    static constexpr int MaxAcceptsPerPass = 8;
    static constexpr int64_t AcceptPauseMs = 100;

    ClientId NextId();
    void Drop(ClientId client);

    Server* m_server = nullptr;
    AcceptHook* m_accept_hook = nullptr;
    int m_listener = -1;
    bool m_log = false;
    int m_error = 0;
    int64_t m_paused_until = -1;
    ClientId m_last_id = 0;
    std::map<ClientId, int> m_clients;
    // The process that connected, from SO_PEERCRED at accept; 0 when the kernel gave none. The one
    // source of a Force Quit's target.
    std::map<ClientId, int64_t> m_processes;
    // Bytes Map has mapped since the current ReadClient began: every Map is inside its Receive.
    uint64_t m_mapped_in_read = 0;
};

} // namespace FeatherOS::Desktop

#endif
