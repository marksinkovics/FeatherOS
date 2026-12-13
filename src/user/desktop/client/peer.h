#ifndef FEATHEROS_USER_DESKTOP_CLIENT_PEER_H
#define FEATHEROS_USER_DESKTOP_CLIENT_PEER_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop
{

// Everything the client library needs from the system, so the library includes no system header
// and the host tests run it against a scripted server. Nothing here may block but Wait.
class Peer
{
public:
    enum class Io : uint8_t
    {
        Done,       // count is set and not 0
        WouldBlock, // nothing moved, try again when Wait says so
        Closed,     // the other end is gone
        Failed,
    };

    enum class Rejoin : uint8_t
    {
        Joined,
        Later,
        Never,
    };

    static constexpr uint32_t Readable = 1;
    static constexpr uint32_t Writable = 2;
    static constexpr uint32_t Broken = 4;
    // The bits of Wait's result for the descriptor given to Watch.
    static constexpr uint32_t WatchReadable = 8;
    static constexpr uint32_t WatchWritable = 16;
    static constexpr uint32_t WatchBroken = 32;

    Peer() = default;
    Peer(const Peer&) = delete;
    Peer& operator=(const Peer&) = delete;
    virtual ~Peer() = default;

    // A read ends at one message boundary of the kernel's choosing, at most 2048 bytes. A
    // descriptor the server sends is closed by the peer: the protocol has none in this direction.
    virtual Io Read(uint8_t* buffer, size_t capacity, size_t* count) = 0;
    virtual Io Write(const uint8_t* bytes, size_t length, size_t* count) = 0;
    // The descriptor travels with the first byte written (D5), so a write that says Done has
    // delivered it, and a write that does not has not.
    virtual Io WriteWithDescriptor(const uint8_t* bytes, size_t length, int descriptor,
                                   size_t* count) = 0;

    // Waits for any of the interest bits, a negative timeout for ever. Returns the bits that are
    // ready, 0 for a timeout or a signal. An interest of 0 waits for the watched descriptors
    // alone, also while closed.
    virtual uint32_t Wait(uint32_t interest, int timeout_ms) = 0;
    // A second descriptor Wait polls with the socket (Readable and Writable select the interest),
    // for a program that serves something besides the compositor; none for a negative one. A peer
    // that has no use for it ignores it.
    virtual void Watch(int descriptor, uint32_t interest)
    {
        (void)descriptor;
        (void)interest;
    }
    // More descriptors Wait polls for input, for a program that serves several; any of them
    // ready sets WatchReadable. The set replaces the last one.
    virtual void WatchReaders(const int* descriptors, size_t count)
    {
        (void)descriptors;
        (void)count;
    }
    // One attempt at a new connection to the server this peer lost, after Close. Never when it
    // must not be made again (docs/design/compositor-restart.md).
    virtual Rejoin Reconnect()
    {
        return Rejoin::Never;
    }
    virtual int64_t NowMilliseconds() = 0;
    // The socket, for a program's own poll; negative once closed.
    virtual int Descriptor() const = 0;
    virtual void Close() = 0;

    // A memory object of at least `bytes` bytes, sized once, mapped read-write from offset 0.
    // False leaves nothing open and nothing mapped.
    virtual bool CreateMemory(uint64_t bytes, int* descriptor, uint32_t** pixels) = 0;
    virtual void Unmap(uint32_t* pixels, uint64_t bytes) = 0;
    virtual void CloseDescriptor(int descriptor) = 0;
};

} // namespace FeatherOS::Desktop

#endif
