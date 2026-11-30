#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_TRANSPORT_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_TRANSPORT_H

#include "user/desktop/compositor/server.h"

#include <stddef.h>
#include <stdint.h>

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

    void BindServer(Server* server);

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
    MapError Map(int descriptor, uint64_t bytes, uint32_t** pixels) override;
    void Unmap(uint32_t* pixels, uint64_t bytes) override;
    void CloseDescriptor(int descriptor) override;
    void Disconnect(ClientId client) override;

private:
    static constexpr size_t ReadChunk = 2048; // what the kernel hands over per read
    static constexpr size_t MaxRights = 8;    // descriptors per message
    static constexpr int MaxAcceptsPerPass = 8;
    static constexpr int64_t AcceptPauseMs = 100;

    ClientId NextId();
    void Drop(ClientId client);

    Server* m_server = nullptr;
    int m_listener = -1;
    int m_error = 0;
    int64_t m_paused_until = -1;
    ClientId m_last_id = 0;
    std::map<ClientId, int> m_clients;
    // Bytes Map has mapped since the current ReadClient began: every Map is inside its Receive.
    uint64_t m_mapped_in_read = 0;
};

} // namespace FeatherOS::Desktop

#endif
