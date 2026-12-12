#ifndef FEATHEROS_IPC_LOCAL_SOCKET_H
#define FEATHEROS_IPC_LOCAL_SOCKET_H

#include "kernel/accounts.h"
#include "user/syscall_abi.h"

#include <stdint.h>

// Local (AF_UNIX) stream sockets on abstract names (D8-D10 in docs/design/M36.md). Functions return
// the value a syscall hands back: a result, or a User::SyscallError* code. Buffers are kernel
// memory.
//
// One spinlock covers every endpoint, the name table and the buffer count, and it is a leaf: no
// call here holds it across a call into Files, across anything that sleeps but its own wait on an
// endpoint's queue (which drops it), or across Poll::Notify, and no wait is entered with a
// condition not checked under it. A wake-up of an endpoint's queue, which may be the peer's, is
// posted with the lock held, so the peer cannot be freed under it. Each endpoint belongs to one
// open file, which closes it only once no call holds the file; the endpoints that refer to it
// (the peer, a listener's backlog, the name table) are cleared by Close under the lock.
//
// Memory is bounded: a connected endpoint holds one BufferSize ring from the kernel heap, at most
// MaximumBuffers rings exist at once (32 MiB; a socketpair or connection takes two) and at most
// MaximumNames names are bound. Past the first CreatePair and Connect fail with
// SyscallErrorNoBuffers, and past the second Bind. A socket nobody connected has no ring.
namespace FeatherOS::LocalSockets
{

constexpr uint64_t BufferSize = User::LocalSocketBufferSize;
constexpr uint32_t MaximumFiles = User::MaximumPassedDescriptors;
// Messages that carry files and are still queued; the sender waits for a free record.
constexpr uint32_t MaximumAttachments = 32;
constexpr uint32_t MaximumNameLength = User::MaximumLocalNameLength;
constexpr uint32_t MaximumNames = 128;
constexpr uint32_t MaximumBuffers = 512;
constexpr uint32_t MaximumBacklog = static_cast<uint32_t>(User::MaximumListenBacklog);
// poll reports an endpoint writable once the peer's ring has this much room.
constexpr uint64_t WritableSpace = 4096;

// A ring of bytes with the files that travel with some of them (D11). A record stands at the first
// byte of the message that carried the files: the read that takes that byte takes the files, and a
// read never runs past the first byte of the next record, so one read never mixes bytes from both
// sides of a carrying message's start. The files are opaque to the queue. Not thread-safe: its
// owner locks.
class ByteQueue
{
public:
    // The ring, from the kernel heap; false without memory.
    bool Allocate();
    // Takes a ring a caller allocated with Memory::Allocate(BufferSize), for a queue that has none.
    void Attach(uint8_t* storage);
    // Frees the ring; the bytes and records are gone, and the files in them are not released.
    void Free();
    bool Allocated() const;
    uint64_t Size() const;
    uint64_t Space() const;
    uint32_t FreeAttachments() const;
    // Appends up to length bytes, as many as fit, and returns how many. With file_count above 0
    // the files travel with the first byte appended; that needs length above 0, at most
    // MaximumFiles files, room for one byte and a free record, and else appends nothing.
    // The record keeps payer, whose InFlight charge for the files the caller made goes back when
    // the files are read or discarded.
    uint64_t Write(const void* data, uint64_t length, void* const* files, uint32_t file_count,
                   const Accounts::Payer& payer = {});
    // Copies up to capacity bytes, as many as D11 allows, and returns how many. If the first byte
    // is the start of a carrying message, its files go to files (room for MaximumFiles) and
    // their count to file_count; else file_count is 0.
    uint64_t Read(void* buffer, uint64_t capacity, void** files, uint32_t* file_count);
    // Drops every record, calling release for each file in it when release is not null.
    void Discard(void (*release)(void* file));

private:
    struct Record
    {
        uint64_t position;
        uint32_t count;
        Accounts::Payer payer;
        void* files[MaximumFiles];
    };

    uint8_t* storage = nullptr;
    uint64_t start = 0;
    uint64_t length = 0;
    // Counted over the queue's life, so a record's position is absolute.
    uint64_t read_position = 0;
    uint64_t write_position = 0;
    Record records[MaximumAttachments] = {};
    uint32_t record_start = 0;
    uint32_t record_count = 0;
};

// Abstract names, each owned by one socket (the pointer is only an identity), at most
// MaximumNames at once.
class NameTable
{
public:
    enum class Result : uint8_t
    {
        Bound,
        InUse,
        Full,
        Invalid,
    };

    // Invalid for a length of 0 or above MaximumNameLength or a null owner.
    Result Bind(const char* name, uint32_t length, const void* owner);
    // Frees the name that owner holds, if any.
    void Release(const void* owner);
    // The owner of the name, or null.
    const void* Find(const char* name, uint32_t length) const;
    uint32_t Count() const;

private:
    struct Entry
    {
        const void* owner = nullptr;
        uint8_t length = 0;
        char name[MaximumNameLength] = {};
    };

    Entry entries[MaximumNames] = {};
};

struct Endpoint;

// True once the caller should stop waiting, such as after Ctrl+C.
using InterruptCheck = bool (*)();
// Called, with no lock held, for a file that is still queued when its endpoint closes or that a
// receiver did not want.
using FileRelease = void (*)(void* file);
// Before any endpoint carries files. Files that die queued are dropped without it.
void SetFileRelease(FileRelease release);

// An unconnected socket: no buffer yet, no name. nullptr without memory, or when payer cannot be
// charged its bytes. Every charge an endpoint takes goes back, to the payer that made it, when it
// is closed; a connection's rings and the server's endpoint are the connector's.
Endpoint* Create(const Accounts::Payer& payer = {});
// Two connected endpoints, each with a ring; owner is the process ID both report as the peer's,
// with the credentials of a pair (Security::PairPeerCredentials). SyscallErrorNoBuffers or
// SyscallErrorNoMemory, with nothing created.
uint64_t CreatePair(uint64_t owner, Endpoint** first, Endpoint** second,
                    const Accounts::Payer& payer = {});
// Frees the endpoint once no call holds it: unbinds it, hangs up its peer (which reads what is
// queued, then 0, and whose sends fail with SyscallErrorBrokenPipe), closes the connections still
// in a listener's backlog and releases the files still queued.
void Close(Endpoint* endpoint);
// For an endpoint whose last descriptor closed while a call still holds it: a call that would wait
// on it fails with SyscallErrorBadDescriptor. Closes nothing; Close runs once the call returns.
void Revoke(Endpoint* endpoint);

// SyscallErrorInvalidArgument for a bad name (zero length, above MaximumNameLength, first byte
// not 0: a file path) or a socket that is not unbound, SyscallErrorAddressInUse for a taken name,
// SyscallErrorNoBuffers for a full table.
uint64_t Bind(Endpoint* endpoint, const char* name, uint32_t length,
              const Accounts::Payer& payer = {});
// A bound socket listens, keeping up to backlog connections (1 to MaximumBacklog, others cut to
// the nearest) for Accept; Listen again changes the limit. owner is the caller's credentials at
// this call, which clients report as their peer's; a later Listen, also by another holder of the
// socket, replaces them for later connections only.
// SyscallErrorInvalidArgument for an unbound or connected socket.
uint64_t Listen(Endpoint* endpoint, uint64_t backlog, const User::PeerCredentials& owner);
// Connects at once to the listener of the name, so the caller may send before it accepts; owner
// is the connecting process's credentials as the call took them, the server side's peer.
// SyscallErrorConnectionRefused for no listener, SyscallErrorAlreadyConnected,
// SyscallErrorInvalidArgument for a listening socket or a bad name. With the backlog full it waits
// for room, or non-blocking fails with SyscallErrorWouldBlock; the wait ends, with the same checks
// again, when a connection is accepted or a listener closes.
uint64_t Connect(Endpoint* endpoint, const char* name, uint32_t length,
                 const User::PeerCredentials& owner, InterruptCheck interrupted, bool nonblocking,
                 const Accounts::Payer& payer = {});
// The oldest connection of a listener, even one whose client already closed, which then reads
// what it sent and then 0. Waits for one, or non-blocking fails with SyscallErrorWouldBlock.
// SyscallErrorInvalidArgument for a socket that is not listening. The caller owns the new
// endpoint: a file, or Close.
uint64_t Accept(Endpoint* listener, Endpoint** connection, InterruptCheck interrupted,
                bool nonblocking);

// Sends all of length bytes, waiting for room as often as needed, to the peer's ring; bytes of
// one call may interleave with another sender's on the same socket, once the call has to wait.
// Non-blocking, it sends what fits and fails with SyscallErrorWouldBlock when not even one byte
// does. An interruption or a revoke after some bytes went returns their count; without any it is
// SyscallErrorInterrupted or SyscallErrorBadDescriptor. SyscallErrorBrokenPipe once the peer has
// closed or shut down reading, or this end shut down writing; SyscallErrorNotConnected for a
// socket that is not connected. With file_count above 0 the files travel with the first byte
// sent; length must then be above 0 and a message that cannot take them waits for a free record.
uint64_t Send(Endpoint* endpoint, const void* buffer, uint64_t length, void* const* files,
              uint32_t file_count, InterruptCheck interrupted, bool nonblocking,
              const Accounts::Payer& payer = {});
// Waits until something is queued, then returns up to capacity bytes of it (D11): 0 once the queue
// is empty and nothing more can come (the peer closed or shut down writing, or this end shut down
// reading). Files that travel with the first byte go to files, with room for MaximumFiles, and
// their count to file_count; with files null they are passed to the release function instead.
// Non-blocking, SyscallErrorWouldBlock instead of waiting; SyscallErrorInterrupted and
// SyscallErrorBadDescriptor as for Send; SyscallErrorNotConnected for a socket that is not
// connected.
uint64_t Receive(Endpoint* endpoint, void* buffer, uint64_t capacity, void** files,
                 uint32_t* file_count, InterruptCheck interrupted, bool nonblocking);
// how is a User::SocketShutdown* value. The peer then reads 0 after what is queued (writing
// shut), or its sends fail (reading shut). SyscallErrorNotConnected for an unconnected socket.
uint64_t Shutdown(Endpoint* endpoint, uint64_t how);
// The socket's name, or with peer the connected peer's, in name (MaximumNameLength bytes) and
// length; length 0 for none, which an unbound socket and an unnamed client have. A server-side
// connection has the listener's name. SyscallErrorNotConnected for peer on an unconnected socket.
uint64_t Name(Endpoint* endpoint, bool peer, char* name, uint32_t* length);
// The process ID of the peer's maker, which stays after the peer has gone.
uint64_t PeerProcess(Endpoint* endpoint, uint64_t* process);
// The credentials the peer's maker had when it made that end (a copy, which stays).
// SyscallErrorNotConnected for an unconnected socket.
uint64_t PeerCredentials(Endpoint* endpoint, User::PeerCredentials* credentials);
// User::Poll* events. Listening: readable with a connection waiting. Connected: readable with
// bytes queued or at the end of the stream; writable with WritableSpace of room in the peer's ring
// or when a send fails at once; PollHangUp once the peer has closed or both directions are shut
// down, and PollError, with the peer closed, since a send would fail. Unconnected: PollHangUp.
int16_t PollEvents(Endpoint* endpoint);

// For tests: rings and bound names in use now.
uint32_t BuffersInUse();
uint32_t NamesInUse();

} // namespace FeatherOS::LocalSockets

#endif
