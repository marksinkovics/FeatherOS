#include "kernel/ipc/local_socket.h"

#include "kernel/memory/heap.h"
#include "kernel/poll.h"
#include "kernel/scheduler.h"
#include "kernel/security/credentials.h"
#include "kernel/string/memory_functions.h"
#include "kernel/sync/spinlock.h"

#include <atomic>

namespace FeatherOS::LocalSockets
{

bool ByteQueue::Allocate()
{
    auto* memory = static_cast<uint8_t*>(Memory::Allocate(BufferSize));
    if (memory == nullptr)
    {
        return false;
    }
    Attach(memory);
    return true;
}

void ByteQueue::Attach(uint8_t* ring)
{
    storage = ring;
}

void ByteQueue::Free()
{
    if (storage != nullptr)
    {
        Memory::Deallocate(storage);
    }
    storage = nullptr;
    start = 0;
    length = 0;
    record_start = 0;
    record_count = 0;
}

bool ByteQueue::Allocated() const
{
    return storage != nullptr;
}

uint64_t ByteQueue::Size() const
{
    return length;
}

uint64_t ByteQueue::Space() const
{
    return storage == nullptr ? 0 : BufferSize - length;
}

uint32_t ByteQueue::FreeAttachments() const
{
    return MaximumAttachments - record_count;
}

uint64_t ByteQueue::Write(const void* data, uint64_t count, void* const* files, uint32_t file_count,
                          const Accounts::Payer& payer)
{
    const bool carries = file_count > 0;
    if (storage == nullptr || (carries && (count == 0 || file_count > MaximumFiles ||
                                           record_count == MaximumAttachments)))
    {
        return 0;
    }
    const uint64_t room = BufferSize - length;
    const uint64_t size = count < room ? count : room;
    if (size == 0)
    {
        return 0;
    }
    if (carries)
    {
        Record& record = records[(record_start + record_count) % MaximumAttachments];
        record.position = write_position;
        record.count = file_count;
        record.payer = payer;
        for (uint32_t index = 0; index < file_count; ++index)
        {
            record.files[index] = files[index];
        }
        ++record_count;
    }
    const auto* source = static_cast<const uint8_t*>(data);
    const uint64_t tail = (start + length) % BufferSize;
    const uint64_t first = size < BufferSize - tail ? size : BufferSize - tail;
    memcpy(storage + tail, source, first);
    memcpy(storage, source + first, size - first);
    length += size;
    write_position += size;
    return size;
}

uint64_t ByteQueue::Read(void* buffer, uint64_t capacity, void** files, uint32_t* file_count)
{
    *file_count = 0;
    uint64_t size = capacity < length ? capacity : length;
    bool takes = false;
    if (record_count > 0)
    {
        const Record& front = records[record_start];
        uint64_t limit;
        if (front.position == read_position)
        {
            takes = true;
            limit = record_count > 1
                        ? records[(record_start + 1) % MaximumAttachments].position - read_position
                        : length;
        }
        else
        {
            limit = front.position - read_position;
        }
        size = size < limit ? size : limit;
    }
    if (size == 0)
    {
        return 0;
    }
    if (takes)
    {
        const Record& front = records[record_start];
        for (uint32_t index = 0; index < front.count; ++index)
        {
            files[index] = front.files[index];
        }
        *file_count = front.count;
        Accounts::Uncharge(front.payer, Accounts::Resource::InFlight, front.count);
        record_start = (record_start + 1) % MaximumAttachments;
        --record_count;
    }
    auto* destination = static_cast<uint8_t*>(buffer);
    const uint64_t first = size < BufferSize - start ? size : BufferSize - start;
    memcpy(destination, storage + start, first);
    memcpy(destination + first, storage, size - first);
    start = (start + size) % BufferSize;
    length -= size;
    read_position += size;
    return size;
}

void ByteQueue::Discard(void (*release)(void* file))
{
    for (; record_count > 0; --record_count)
    {
        const Record& front = records[record_start];
        Accounts::Uncharge(front.payer, Accounts::Resource::InFlight, front.count);
        for (uint32_t index = 0; release != nullptr && index < front.count; ++index)
        {
            release(front.files[index]);
        }
        record_start = (record_start + 1) % MaximumAttachments;
    }
}

NameTable::Result NameTable::Bind(const char* name, uint32_t length, const void* owner)
{
    if (name == nullptr || owner == nullptr || length == 0 || length > MaximumNameLength)
    {
        return Result::Invalid;
    }
    Entry* free_entry = nullptr;
    for (Entry& entry : entries)
    {
        if (entry.owner == nullptr)
        {
            if (free_entry == nullptr)
            {
                free_entry = &entry;
            }
        }
        else if (entry.length == length && memcmp(entry.name, name, length) == 0)
        {
            return Result::InUse;
        }
    }
    if (free_entry == nullptr)
    {
        return Result::Full;
    }
    free_entry->owner = owner;
    free_entry->length = static_cast<uint8_t>(length);
    memcpy(free_entry->name, name, length);
    return Result::Bound;
}

void NameTable::Release(const void* owner)
{
    for (Entry& entry : entries)
    {
        if (entry.owner == owner && owner != nullptr)
        {
            entry.owner = nullptr;
            entry.length = 0;
        }
    }
}

const void* NameTable::Find(const char* name, uint32_t length) const
{
    for (const Entry& entry : entries)
    {
        if (entry.owner != nullptr && entry.length == length &&
            memcmp(entry.name, name, length) == 0)
        {
            return entry.owner;
        }
    }
    return nullptr;
}

uint32_t NameTable::Count() const
{
    uint32_t count = 0;
    for (const Entry& entry : entries)
    {
        count += entry.owner != nullptr ? 1 : 0;
    }
    return count;
}

namespace
{

constinit Sync::SpinLock lock;
// Connections wait here for room in a listener's backlog; the wait names no listener, so a
// listener that closes meanwhile leaves nothing dangling, and each waiter looks the name up again.
constinit Scheduler::WaitQueue backlog_room;
constinit NameTable names GUARDED_BY(lock);
uint32_t buffers_in_use GUARDED_BY(lock) = 0;
// Set before endpoints carry files; atomic because every file-creating call sets it again.
std::atomic<FileRelease> file_release = nullptr;

enum class State : uint8_t
{
    Unbound,
    Bound,
    Listening,
    Connected,
};

} // namespace

struct Endpoint
{
    State state GUARDED_BY(lock);
    bool revoked GUARDED_BY(lock);
    // Holds a name in the table.
    bool named GUARDED_BY(lock);
    bool shut_read GUARDED_BY(lock);
    bool shut_write GUARDED_BY(lock);
    // The peer's side, kept here so that they hold after the peer is gone.
    bool peer_closed GUARDED_BY(lock);
    bool peer_shut_read GUARDED_BY(lock);
    bool peer_shut_write GUARDED_BY(lock);
    uint8_t name_length GUARDED_BY(lock);
    uint8_t peer_name_length GUARDED_BY(lock);
    char name[MaximumNameLength] GUARDED_BY(lock);
    char peer_name[MaximumNameLength] GUARDED_BY(lock);
    // What a listener reports to its clients: the caller of its last Listen, as it was then.
    User::PeerCredentials owner GUARDED_BY(lock);
    // The peer's maker as it was when it made its end; never read from the process afterwards.
    User::PeerCredentials peer_credentials GUARDED_BY(lock);
    // Null for an endpoint that is not connected or whose peer closed.
    Endpoint* peer GUARDED_BY(lock);
    uint32_t backlog_count GUARDED_BY(lock);
    uint32_t backlog_limit GUARDED_BY(lock);
    Endpoint* backlog[MaximumBacklog] GUARDED_BY(lock);
    ByteQueue receive GUARDED_BY(lock);
    // What each charge on this endpoint went to, so each goes back to exactly that: the endpoint
    // itself, its ring (made by whoever connected it) and its name. payer is set in Create, before
    // anything else can reach the endpoint.
    Accounts::Payer payer;
    Accounts::Payer ring_payer GUARDED_BY(lock);
    Accounts::Payer name_payer GUARDED_BY(lock);
    // Readers wait here, and so does a listener's Accept; senders wait on writable for room in the
    // peer's ring.
    Scheduler::WaitQueue readable;
    Scheduler::WaitQueue writable;
};

namespace
{

bool Interrupted(InterruptCheck interrupted)
{
    return interrupted != nullptr && interrupted();
}

bool ValidName(const char* name, uint32_t length)
{
    return name != nullptr && length >= 1 && length <= MaximumNameLength;
}

// Nothing more will arrive once the queue is empty.
bool ReadEnded(const Endpoint& endpoint) REQUIRES(lock)
{
    return endpoint.shut_read || endpoint.peer_closed || endpoint.peer_shut_write;
}

bool SendBroken(const Endpoint& endpoint) REQUIRES(lock)
{
    return endpoint.shut_write || endpoint.peer_closed || endpoint.peer_shut_read;
}

// A ring is one LocalConnections of its payer and BufferSize of its kernel bytes.
uint64_t ReserveBuffers(uint32_t count, const Accounts::Payer& payer)
{
    Sync::SpinLockGuard guard(lock);
    if (buffers_in_use + count > MaximumBuffers ||
        !Accounts::Charge(payer, Accounts::Resource::LocalConnections, count))
    {
        return User::SyscallErrorNoBuffers;
    }
    if (!Accounts::Charge(payer, Accounts::Resource::KernelBytes, count * BufferSize))
    {
        Accounts::Uncharge(payer, Accounts::Resource::LocalConnections, count);
        return User::SyscallErrorNoMemory;
    }
    buffers_in_use += count;
    return 0;
}

void ReleaseBuffers(uint32_t count, const Accounts::Payer& payer)
{
    Sync::SpinLockGuard guard(lock);
    buffers_in_use -= count;
    Accounts::Uncharge(payer, Accounts::Resource::LocalConnections, count);
    Accounts::Uncharge(payer, Accounts::Resource::KernelBytes, count * BufferSize);
}

// Gives a ring to an endpoint nothing else can reach yet.
uint64_t GiveBuffer(Endpoint* endpoint, const Accounts::Payer& payer) NO_THREAD_SAFETY_ANALYSIS
{
    const uint64_t reserved = ReserveBuffers(1, payer);
    if (reserved != 0)
    {
        return reserved;
    }
    if (!endpoint->receive.Allocate())
    {
        ReleaseBuffers(1, payer);
        return User::SyscallErrorNoMemory;
    }
    endpoint->ring_payer = payer;
    return 0;
}

// Frees an endpoint that Close has unlinked from every other: nothing refers to it any more, so
// it needs no lock.
void Dispose(Endpoint* endpoint) NO_THREAD_SAFETY_ANALYSIS
{
    const bool counted = endpoint->receive.Allocated();
    endpoint->receive.Discard(file_release.load());
    endpoint->receive.Free();
    if (counted)
    {
        ReleaseBuffers(1, endpoint->ring_payer);
    }
    Accounts::Uncharge(endpoint->payer, Accounts::Resource::KernelBytes, sizeof(Endpoint));
    Memory::Deallocate(endpoint);
}

void CopyName(char (&to)[MaximumNameLength], uint8_t& to_length, const char* from, uint32_t length)
{
    for (uint32_t index = 0; index < length; ++index)
    {
        to[index] = from[index];
    }
    to_length = static_cast<uint8_t>(length);
}

Endpoint* FindListenerLocked(const char* name, uint32_t length) REQUIRES(lock)
{
    auto* found = const_cast<Endpoint*>(static_cast<const Endpoint*>(names.Find(name, length)));
    return found != nullptr && found->state == State::Listening ? found : nullptr;
}

// The connection a client opens: the server's endpoint, and a ring for the client, which it only
// gets once the connection is made. Reserved before the lock is taken, as allocating takes the
// heap lock.
struct Prepared
{
    Endpoint* server = nullptr;
    uint8_t* client_ring = nullptr;
    // The connector pays for both rings and the server's endpoint.
    Accounts::Payer payer = {};
};

uint64_t Prepare(Prepared* prepared)
{
    prepared->server = Create(prepared->payer);
    if (prepared->server == nullptr)
    {
        return User::SyscallErrorNoMemory;
    }
    uint64_t result = GiveBuffer(prepared->server, prepared->payer);
    if (result == 0)
    {
        result = ReserveBuffers(1, prepared->payer);
        if (result == 0)
        {
            prepared->client_ring = static_cast<uint8_t*>(Memory::Allocate(BufferSize));
            if (prepared->client_ring == nullptr)
            {
                ReleaseBuffers(1, prepared->payer);
                result = User::SyscallErrorNoMemory;
            }
        }
    }
    if (result != 0)
    {
        Dispose(prepared->server);
        prepared->server = nullptr;
    }
    return result;
}

void Unprepare(Prepared* prepared)
{
    if (prepared->server != nullptr)
    {
        Dispose(prepared->server);
        prepared->server = nullptr;
    }
    if (prepared->client_ring != nullptr)
    {
        Memory::Deallocate(prepared->client_ring);
        prepared->client_ring = nullptr;
        ReleaseBuffers(1, prepared->payer);
    }
}

void WakeBoth(Endpoint* endpoint) REQUIRES(lock)
{
    Scheduler::WakeAll(endpoint->readable);
    Scheduler::WakeAll(endpoint->writable);
}

// The peer of an endpoint that closes: it keeps what is queued and sees the stream end.
void HangUpLocked(Endpoint* endpoint) REQUIRES(lock)
{
    Endpoint* const other = endpoint->peer;
    if (other != nullptr)
    {
        other->peer = nullptr;
        other->peer_closed = true;
        WakeBoth(other);
    }
    endpoint->peer = nullptr;
}

} // namespace

void SetFileRelease(FileRelease release)
{
    file_release.store(release);
}

Endpoint* Create(const Accounts::Payer& payer)
{
    if (!Accounts::Charge(payer, Accounts::Resource::KernelBytes, sizeof(Endpoint)))
    {
        return nullptr;
    }
    auto* endpoint = static_cast<Endpoint*>(Memory::AllocateZeroed(1, sizeof(Endpoint)));
    if (endpoint == nullptr)
    {
        Accounts::Uncharge(payer, Accounts::Resource::KernelBytes, sizeof(Endpoint));
        return nullptr;
    }
    endpoint->payer = payer;
    return endpoint;
}

uint64_t CreatePair(uint64_t owner, Endpoint** first, Endpoint** second,
                    const Accounts::Payer& payer)
{
    Endpoint* const one = Create(payer);
    Endpoint* const two = Create(payer);
    uint64_t result = one == nullptr || two == nullptr ? User::SyscallErrorNoMemory : 0;
    if (result == 0)
    {
        result = GiveBuffer(one, payer);
    }
    if (result == 0)
    {
        result = GiveBuffer(two, payer);
    }
    if (result != 0)
    {
        if (one != nullptr)
        {
            Dispose(one);
        }
        if (two != nullptr)
        {
            Dispose(two);
        }
        return result;
    }
    {
        Sync::SpinLockGuard guard(lock);
        one->peer = two;
        two->peer = one;
        one->state = State::Connected;
        two->state = State::Connected;
        one->peer_credentials = Security::PairPeerCredentials(owner);
        two->peer_credentials = one->peer_credentials;
    }
    *first = one;
    *second = two;
    return 0;
}

void Close(Endpoint* endpoint)
{
    Endpoint* dropped[MaximumBacklog];
    uint32_t dropped_count = 0;
    {
        Sync::SpinLockGuard guard(lock);
        if (endpoint->named)
        {
            names.Release(endpoint);
            Accounts::Uncharge(endpoint->name_payer, Accounts::Resource::LocalNames, 1);
            endpoint->named = false;
        }
        if (endpoint->state == State::Listening)
        {
            for (uint32_t index = 0; index < endpoint->backlog_count; ++index)
            {
                Endpoint* const waiting = endpoint->backlog[index];
                HangUpLocked(waiting);
                dropped[dropped_count++] = waiting;
            }
            endpoint->backlog_count = 0;
            Scheduler::WakeAll(backlog_room);
        }
        else
        {
            HangUpLocked(endpoint);
        }
    }
    Poll::Notify();
    for (uint32_t index = 0; index < dropped_count; ++index)
    {
        Dispose(dropped[index]);
    }
    Dispose(endpoint);
}

void Revoke(Endpoint* endpoint)
{
    {
        Sync::SpinLockGuard guard(lock);
        endpoint->revoked = true;
        WakeBoth(endpoint);
        Scheduler::WakeAll(backlog_room);
    }
    Poll::Notify();
}

uint64_t Bind(Endpoint* endpoint, const char* name, uint32_t length, const Accounts::Payer& payer)
{
    if (!ValidName(name, length) || name[0] != '\0')
    {
        return User::SyscallErrorInvalidArgument;
    }
    Sync::SpinLockGuard guard(lock);
    if (endpoint->state != State::Unbound)
    {
        return User::SyscallErrorInvalidArgument;
    }
    switch (names.Bind(name, length, endpoint))
    {
    case NameTable::Result::Bound:
        if (!Accounts::Charge(payer, Accounts::Resource::LocalNames, 1))
        {
            names.Release(endpoint);
            return User::SyscallErrorNoBuffers;
        }
        endpoint->name_payer = payer;
        break;
    case NameTable::Result::InUse:
        return User::SyscallErrorAddressInUse;
    case NameTable::Result::Full:
        return User::SyscallErrorNoBuffers;
    case NameTable::Result::Invalid:
        return User::SyscallErrorInvalidArgument;
    }
    CopyName(endpoint->name, endpoint->name_length, name, length);
    endpoint->named = true;
    endpoint->state = State::Bound;
    return 0;
}

uint64_t Listen(Endpoint* endpoint, uint64_t backlog, const User::PeerCredentials& owner)
{
    Sync::SpinLockGuard guard(lock);
    if (endpoint->state != State::Bound && endpoint->state != State::Listening)
    {
        return User::SyscallErrorInvalidArgument;
    }
    uint32_t limit = MaximumBacklog;
    if (backlog < MaximumBacklog)
    {
        limit = backlog == 0 ? 1 : static_cast<uint32_t>(backlog);
    }
    endpoint->state = State::Listening;
    endpoint->backlog_limit = limit;
    endpoint->owner = owner;
    return 0;
}

uint64_t Connect(Endpoint* endpoint, const char* name, uint32_t length,
                 const User::PeerCredentials& owner, InterruptCheck interrupted, bool nonblocking,
                 const Accounts::Payer& payer)
{
    if (!ValidName(name, length) || name[0] != '\0')
    {
        return User::SyscallErrorInvalidArgument;
    }
    Prepared prepared;
    prepared.payer = payer;
    uint64_t result = 0;
    bool linked = false;
    uint64_t flags = lock.LockIrqSave();
    for (;;)
    {
        if (endpoint->state == State::Connected)
        {
            result = User::SyscallErrorAlreadyConnected;
            break;
        }
        if (endpoint->state == State::Listening)
        {
            result = User::SyscallErrorInvalidArgument;
            break;
        }
        if (endpoint->revoked)
        {
            result = User::SyscallErrorBadDescriptor;
            break;
        }
        Endpoint* const listener = FindListenerLocked(name, length);
        if (listener == nullptr)
        {
            result = User::SyscallErrorConnectionRefused;
            break;
        }
        if (listener->backlog_count >= listener->backlog_limit)
        {
            if (nonblocking)
            {
                result = User::SyscallErrorWouldBlock;
                break;
            }
            if (Interrupted(interrupted))
            {
                result = User::SyscallErrorInterrupted;
                break;
            }
            Scheduler::WaitOn(backlog_room, lock);
            continue;
        }
        if (prepared.server == nullptr)
        {
            lock.UnlockIrqRestore(flags);
            result = Prepare(&prepared);
            flags = lock.LockIrqSave();
            if (result != 0)
            {
                break;
            }
            // Everything above may have changed meanwhile.
            continue;
        }
        Endpoint* const server = prepared.server;
        server->state = State::Connected;
        server->peer = endpoint;
        server->peer_credentials = owner;
        CopyName(server->name, server->name_length, listener->name, listener->name_length);
        CopyName(server->peer_name, server->peer_name_length, endpoint->name,
                 endpoint->name_length);
        endpoint->state = State::Connected;
        endpoint->peer = server;
        endpoint->peer_credentials = listener->owner;
        endpoint->receive.Attach(prepared.client_ring);
        endpoint->ring_payer = payer;
        CopyName(endpoint->peer_name, endpoint->peer_name_length, listener->name,
                 listener->name_length);
        listener->backlog[listener->backlog_count++] = server;
        prepared.server = nullptr;
        prepared.client_ring = nullptr;
        Scheduler::WakeAll(listener->readable);
        linked = true;
        break;
    }
    lock.UnlockIrqRestore(flags);
    if (linked)
    {
        Poll::Notify();
    }
    Unprepare(&prepared);
    return result;
}

uint64_t Accept(Endpoint* listener, Endpoint** connection, InterruptCheck interrupted,
                bool nonblocking)
{
    uint64_t result = 0;
    Endpoint* accepted = nullptr;
    {
        const uint64_t flags = lock.LockIrqSave();
        if (listener->state != State::Listening)
        {
            result = User::SyscallErrorInvalidArgument;
        }
        while (result == 0)
        {
            if (listener->backlog_count > 0)
            {
                accepted = listener->backlog[0];
                --listener->backlog_count;
                for (uint32_t index = 0; index < listener->backlog_count; ++index)
                {
                    listener->backlog[index] = listener->backlog[index + 1];
                }
                Scheduler::WakeAll(backlog_room);
                break;
            }
            if (nonblocking)
            {
                result = User::SyscallErrorWouldBlock;
            }
            else if (Interrupted(interrupted))
            {
                result = User::SyscallErrorInterrupted;
            }
            else if (listener->revoked)
            {
                result = User::SyscallErrorBadDescriptor;
            }
            else
            {
                Scheduler::WaitOn(listener->readable, lock);
            }
        }
        lock.UnlockIrqRestore(flags);
    }
    if (accepted != nullptr)
    {
        // Room in the backlog changes what a poll on a connecting socket sees too.
        Poll::Notify();
        *connection = accepted;
    }
    return result;
}

uint64_t Send(Endpoint* endpoint, const void* buffer, uint64_t length, void* const* files,
              uint32_t file_count, InterruptCheck interrupted, bool nonblocking,
              const Accounts::Payer& payer)
{
    const auto* source = static_cast<const uint8_t*>(buffer);
    uint64_t total = 0;
    uint64_t result = 0;
    bool carries = file_count > 0;
    const uint64_t flags = lock.LockIrqSave();
    if (endpoint->state != State::Connected)
    {
        lock.UnlockIrqRestore(flags);
        return User::SyscallErrorNotConnected;
    }
    if (carries && (length == 0 || file_count > MaximumFiles))
    {
        lock.UnlockIrqRestore(flags);
        return User::SyscallErrorInvalidArgument;
    }
    Endpoint* wake = nullptr;
    bool done = false;
    // Runs once for length 0, which only reports a broken connection.
    while (!done)
    {
        for (;;)
        {
            if (SendBroken(*endpoint))
            {
                result = total > 0 ? total : User::SyscallErrorBrokenPipe;
                done = true;
                break;
            }
            Endpoint* const target = endpoint->peer;
            if (length == 0)
            {
                done = true;
                break;
            }
            if (target->receive.Space() > 0 && (!carries || target->receive.FreeAttachments() > 0))
            {
                break;
            }
            if (nonblocking)
            {
                result = total > 0 ? total : User::SyscallErrorWouldBlock;
                done = true;
                break;
            }
            if (Interrupted(interrupted))
            {
                result = total > 0 ? total : User::SyscallErrorInterrupted;
                done = true;
                break;
            }
            if (endpoint->revoked)
            {
                result = total > 0 ? total : User::SyscallErrorBadDescriptor;
                done = true;
                break;
            }
            Scheduler::WaitOn(endpoint->writable, lock);
        }
        if (done)
        {
            break;
        }
        Endpoint* const target = endpoint->peer;
        // Room was checked above, so the charge is the only thing that can still refuse.
        if (carries && !Accounts::Charge(payer, Accounts::Resource::InFlight, file_count))
        {
            result = User::SyscallErrorTooManyReferences;
            break;
        }
        const uint64_t sent =
            target->receive.Write(source + total, length - total, carries ? files : nullptr,
                                  carries ? file_count : 0, payer);
        if (carries && sent == 0)
        {
            Accounts::Uncharge(payer, Accounts::Resource::InFlight, file_count);
        }
        carries = false;
        total += sent;
        Scheduler::WakeAll(target->readable);
        wake = target;
        if (total == length)
        {
            result = total;
            done = true;
        }
    }
    lock.UnlockIrqRestore(flags);
    if (wake != nullptr)
    {
        Poll::Notify();
    }
    return result;
}

uint64_t Receive(Endpoint* endpoint, void* buffer, uint64_t capacity, void** files,
                 uint32_t* file_count, InterruptCheck interrupted, bool nonblocking)
{
    void* taken[MaximumFiles];
    uint32_t taken_count = 0;
    uint64_t result = 0;
    bool took = false;
    {
        const uint64_t flags = lock.LockIrqSave();
        if (endpoint->state != State::Connected)
        {
            lock.UnlockIrqRestore(flags);
            if (file_count != nullptr)
            {
                *file_count = 0;
            }
            return User::SyscallErrorNotConnected;
        }
        for (;;)
        {
            if (capacity == 0)
            {
                break;
            }
            if (endpoint->receive.Size() > 0)
            {
                result = endpoint->receive.Read(buffer, capacity, taken, &taken_count);
                took = true;
                if (endpoint->peer != nullptr)
                {
                    Scheduler::WakeAll(endpoint->peer->writable);
                }
                break;
            }
            if (ReadEnded(*endpoint))
            {
                break;
            }
            if (nonblocking)
            {
                result = User::SyscallErrorWouldBlock;
                break;
            }
            if (Interrupted(interrupted))
            {
                result = User::SyscallErrorInterrupted;
                break;
            }
            if (endpoint->revoked)
            {
                result = User::SyscallErrorBadDescriptor;
                break;
            }
            Scheduler::WaitOn(endpoint->readable, lock);
        }
        lock.UnlockIrqRestore(flags);
    }
    if (took)
    {
        Poll::Notify();
    }
    if (files != nullptr)
    {
        for (uint32_t index = 0; index < taken_count; ++index)
        {
            files[index] = taken[index];
        }
        *file_count = taken_count;
    }
    else if (const FileRelease release = file_release.load(); release != nullptr)
    {
        for (uint32_t index = 0; index < taken_count; ++index)
        {
            release(taken[index]);
        }
    }
    return result;
}

uint64_t Shutdown(Endpoint* endpoint, uint64_t how)
{
    if (how != User::SocketShutdownRead && how != User::SocketShutdownWrite &&
        how != User::SocketShutdownBoth)
    {
        return User::SyscallErrorInvalidArgument;
    }
    {
        Sync::SpinLockGuard guard(lock);
        if (endpoint->state != State::Connected)
        {
            return User::SyscallErrorNotConnected;
        }
        Endpoint* const other = endpoint->peer;
        if (how != User::SocketShutdownWrite)
        {
            endpoint->shut_read = true;
            Scheduler::WakeAll(endpoint->readable);
            if (other != nullptr)
            {
                other->peer_shut_read = true;
                Scheduler::WakeAll(other->writable);
            }
        }
        if (how != User::SocketShutdownRead)
        {
            endpoint->shut_write = true;
            Scheduler::WakeAll(endpoint->writable);
            if (other != nullptr)
            {
                other->peer_shut_write = true;
                Scheduler::WakeAll(other->readable);
            }
        }
    }
    Poll::Notify();
    return 0;
}

uint64_t Name(Endpoint* endpoint, bool peer, char* name, uint32_t* length)
{
    Sync::SpinLockGuard guard(lock);
    if (peer && endpoint->state != State::Connected)
    {
        return User::SyscallErrorNotConnected;
    }
    const char* const source = peer ? endpoint->peer_name : endpoint->name;
    const uint32_t size = peer ? endpoint->peer_name_length : endpoint->name_length;
    for (uint32_t index = 0; index < size; ++index)
    {
        name[index] = source[index];
    }
    *length = size;
    return 0;
}

uint64_t PeerProcess(Endpoint* endpoint, uint64_t* process)
{
    Sync::SpinLockGuard guard(lock);
    if (endpoint->state != State::Connected)
    {
        return User::SyscallErrorNotConnected;
    }
    *process = endpoint->peer_credentials.process;
    return 0;
}

uint64_t PeerCredentials(Endpoint* endpoint, User::PeerCredentials* credentials)
{
    Sync::SpinLockGuard guard(lock);
    if (endpoint->state != State::Connected)
    {
        return User::SyscallErrorNotConnected;
    }
    *credentials = endpoint->peer_credentials;
    return 0;
}

int16_t PollEvents(Endpoint* endpoint)
{
    Sync::SpinLockGuard guard(lock);
    if (endpoint->state == State::Listening)
    {
        return endpoint->backlog_count > 0 ? User::PollReadable : 0;
    }
    if (endpoint->state != State::Connected)
    {
        return User::PollHangUp;
    }
    int events = 0;
    if (endpoint->receive.Size() > 0 || ReadEnded(*endpoint))
    {
        events |= User::PollReadable;
    }
    if (endpoint->peer_closed || (endpoint->shut_read && endpoint->shut_write))
    {
        events |= User::PollHangUp;
    }
    if (endpoint->peer_closed)
    {
        events |= User::PollError;
    }
    else if (SendBroken(*endpoint) || endpoint->peer->receive.Space() >= WritableSpace)
    {
        events |= User::PollWritable;
    }
    return static_cast<int16_t>(events);
}

uint32_t BuffersInUse()
{
    Sync::SpinLockGuard guard(lock);
    return buffers_in_use;
}

uint32_t NamesInUse()
{
    Sync::SpinLockGuard guard(lock);
    return names.Count();
}

} // namespace FeatherOS::LocalSockets
