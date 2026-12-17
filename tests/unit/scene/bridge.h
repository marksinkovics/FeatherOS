#ifndef FEATHEROS_TESTS_UNIT_SCENE_BRIDGE_H
#define FEATHEROS_TESTS_UNIT_SCENE_BRIDGE_H

#include "user/desktop/client/peer.h"
#include "user/desktop/compositor/server.h"

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace FeatherOS::Testing
{

class BridgePeer;

// The sockets and memory objects between the real client library and the real server, in one
// process: what the system would be. A client's mapping and the server's of one object are the
// same pixels.
class Bridge final : public Desktop::Transport
{
public:
    using Memory = std::shared_ptr<std::vector<uint32_t>>;

    // What one write of a client left for the server to read.
    struct Chunk
    {
        std::vector<uint8_t> bytes;
        int descriptor = -1;
    };

    struct Link
    {
        std::deque<Chunk> to_server;
        std::deque<uint8_t> to_client;
        bool closed_by_server = false;
        bool closed_by_client = false;
        // The server was told the client is gone. The link stays, so that a program that outlives
        // its connection finds it closed.
        bool gone = false;
    };

    int Open(Memory memory);
    Memory Find(int descriptor) const;
    Link& LinkOf(Desktop::ClientId client);
    std::map<Desktop::ClientId, Link>& Links();
    // The compositor runs after every write of a client, as when it is scheduled between two
    // messages of a slow client.
    void SetPumpOnWrite(bool on);
    bool PumpOnWrite() const;
    // All the bytes ever mapped for the server.
    uint64_t Mapped() const;

    int64_t Send(Desktop::ClientId client, const uint8_t* bytes, size_t length) override;
    MapError Map(int descriptor, uint64_t bytes, bool writable, uint32_t** pixels) override;
    // Whether the server holds a writable mapping of these pixels.
    bool Writable(const uint32_t* pixels) const;
    void Unmap(uint32_t* pixels, uint64_t bytes) override;
    void CloseDescriptor(int descriptor) override;
    void Disconnect(Desktop::ClientId client) override;
    bool Kill(Desktop::ClientId client) override;
    void ForceQuitRefused(Desktop::ClientId client) override;

private:
    std::map<int, Memory> m_descriptors;
    std::multiset<const uint32_t*> m_writable;
    std::multimap<const uint32_t*, Memory> m_mappings;
    std::map<Desktop::ClientId, Link> m_links;
    int m_next_descriptor = 100;
    bool m_pump_on_write = false;
    uint64_t m_mapped = 0;
};

// A client's end. `pump` runs the compositor once and moves the clock on, which is what a wait
// that may block stands for with one thread.
class BridgePeer final : public Desktop::Peer
{
public:
    BridgePeer(Bridge& bridge, Desktop::ClientId client, const int64_t& now,
               std::function<void()> pump);

    Io Read(uint8_t* buffer, size_t capacity, size_t* count) override;
    Io Write(const uint8_t* bytes, size_t length, size_t* count) override;
    Io WriteWithDescriptor(const uint8_t* bytes, size_t length, int descriptor,
                           size_t* count) override;
    uint32_t Wait(uint32_t interest, int timeout_ms) override;
    int64_t NowMilliseconds() override;
    int Descriptor() const override;
    void Close() override;
    bool CreateMemory(uint64_t bytes, int* descriptor, uint32_t** pixels) override;
    void Unmap(uint32_t* pixels, uint64_t bytes) override;
    void CloseDescriptor(int descriptor) override;

private:
    uint32_t Ready(uint32_t interest);

    Bridge& m_bridge;
    Desktop::ClientId m_client;
    const int64_t& m_now;
    std::function<void()> m_pump;
    std::map<const uint32_t*, Bridge::Memory> m_mappings;
};

} // namespace FeatherOS::Testing

#endif
