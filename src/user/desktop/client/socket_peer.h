#ifndef FEATHEROS_USER_DESKTOP_CLIENT_SOCKET_PEER_H
#define FEATHEROS_USER_DESKTOP_CLIENT_SOCKET_PEER_H

#include "user/desktop/client/peer.h"

#include <string>
#include <vector>

namespace FeatherOS::Desktop
{

// The Peer over a local socket and memfd objects (M36). The socket is non-blocking; only Wait
// blocks. Not built into the host tests.
class SocketPeer final : public Peer
{
public:
    SocketPeer() = default;
    ~SocketPeer() override;

    // Connects to the abstract name, FEATHER_DISPLAY or the default one for a null name, trying
    // again every 100 ms while nothing listens (the compositor may be starting) for up to
    // timeout_ms. errno holds the reason of a failure.
    bool Connect(const char* name, int timeout_ms);

    Io Read(uint8_t* buffer, size_t capacity, size_t* count) override;
    Io Write(const uint8_t* bytes, size_t length, size_t* count) override;
    Io WriteWithDescriptor(const uint8_t* bytes, size_t length, int descriptor,
                           size_t* count) override;
    uint32_t Wait(uint32_t interest, int timeout_ms) override;
    void Watch(int descriptor, uint32_t interest) override;
    void WatchReaders(const int* descriptors, size_t count) override;
    Rejoin Reconnect() override;
    int64_t NowMilliseconds() override;
    int Descriptor() const override;
    void Close() override;
    bool CreateMemory(uint64_t bytes, int* descriptor, uint32_t** pixels) override;
    void Unmap(uint32_t* pixels, uint64_t bytes) override;
    void CloseDescriptor(int descriptor) override;

private:
    int m_socket = -1;
    // What Reconnect holds the next server to: the first one's name and user, and the
    // parent `desktop` or whatever started the program still being there.
    std::string m_name;
    uint32_t m_server_user = 0;
    bool m_server_known = false;
    long m_parent = 0;
    int m_watched = -1;
    uint32_t m_watch_interest = 0;
    std::vector<int> m_readers;
};

} // namespace FeatherOS::Desktop

#endif
