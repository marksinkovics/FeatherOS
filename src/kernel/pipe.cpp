#include "pipe.h"

#include "kernel/memory/heap.h"
#include "kernel/poll.h"
#include "kernel/scheduler.h"
#include "kernel/sync/spinlock.h"
#include "user/syscall_abi.h"

namespace FeatherOS::Pipes
{

struct Pipe
{
    Sync::SpinLock lock;
    // Readers wait here for data, and writers for space.
    Scheduler::WaitQueue readable;
    Scheduler::WaitQueue writable;
    uint8_t data[Capacity] GUARDED_BY(lock);
    uint64_t start GUARDED_BY(lock);
    uint64_t length GUARDED_BY(lock);
    uint32_t readers GUARDED_BY(lock);
    uint32_t writers GUARDED_BY(lock);
    // Set when the last descriptor of an end closes while a call still holds it: a call that would
    // wait on that end fails instead. The end itself closes when the call returns.
    bool read_revoked GUARDED_BY(lock);
    bool write_revoked GUARDED_BY(lock);
    Accounts::Payer payer;
};

namespace
{

bool Interrupted(InterruptCheck interrupted)
{
    return interrupted != nullptr && interrupted();
}

} // namespace

Pipe* Create(const Accounts::Payer& payer)
{
    if (!Accounts::Charge(payer, Accounts::Resource::KernelBytes, sizeof(Pipe)))
    {
        return nullptr;
    }
    auto* pipe = static_cast<Pipe*>(Memory::AllocateZeroed(1, sizeof(Pipe)));
    if (pipe == nullptr)
    {
        Accounts::Uncharge(payer, Accounts::Resource::KernelBytes, sizeof(Pipe));
        return nullptr;
    }
    pipe->payer = payer;
    Sync::SpinLockGuard guard(pipe->lock);
    pipe->readers = 1;
    pipe->writers = 1;
    return pipe;
}

void CloseEnd(Pipe* pipe, bool write_end)
{
    bool unused;
    {
        Sync::SpinLockGuard guard(pipe->lock);
        if (write_end)
        {
            --pipe->writers;
        }
        else
        {
            --pipe->readers;
        }
        unused = pipe->readers == 0 && pipe->writers == 0;
    }
    // Readers then see the end of the data, and writers a broken pipe.
    Scheduler::WakeAll(pipe->readable);
    Scheduler::WakeAll(pipe->writable);
    Poll::Notify();
    if (unused)
    {
        Accounts::Uncharge(pipe->payer, Accounts::Resource::KernelBytes, sizeof(Pipe));
        Memory::Deallocate(pipe);
    }
}

void Revoke(Pipe* pipe, bool write_end)
{
    {
        Sync::SpinLockGuard guard(pipe->lock);
        (write_end ? pipe->write_revoked : pipe->read_revoked) = true;
    }
    Scheduler::WakeAll(write_end ? pipe->writable : pipe->readable);
    Poll::Notify();
}

void ClearRevoked(Pipe* pipe, bool write_end)
{
    Sync::SpinLockGuard guard(pipe->lock);
    (write_end ? pipe->write_revoked : pipe->read_revoked) = false;
}

void AddWriter(Pipe* pipe)
{
    Sync::SpinLockGuard guard(pipe->lock);
    ++pipe->writers;
}

uint64_t Read(Pipe* pipe, void* buffer, uint64_t length, InterruptCheck interrupted,
              bool nonblocking)
{
    if (length == 0)
    {
        return 0;
    }
    const uint64_t flags = pipe->lock.LockIrqSave();
    while (pipe->length == 0 && pipe->writers > 0)
    {
        if (nonblocking || Interrupted(interrupted))
        {
            pipe->lock.UnlockIrqRestore(flags);
            return nonblocking ? User::SyscallErrorWouldBlock : User::SyscallErrorInterrupted;
        }
        if (pipe->read_revoked)
        {
            pipe->lock.UnlockIrqRestore(flags);
            return User::SyscallErrorBadDescriptor;
        }
        Scheduler::WaitOn(pipe->readable, pipe->lock);
    }
    const uint64_t count = length < pipe->length ? length : pipe->length;
    auto* destination = static_cast<uint8_t*>(buffer);
    for (uint64_t index = 0; index < count; ++index)
    {
        destination[index] = pipe->data[(pipe->start + index) % Capacity];
    }
    pipe->start = (pipe->start + count) % Capacity;
    pipe->length -= count;
    pipe->lock.UnlockIrqRestore(flags);
    if (count > 0)
    {
        Scheduler::WakeAll(pipe->writable);
        Poll::Notify();
    }
    return count;
}

uint64_t Write(Pipe* pipe, const void* buffer, uint64_t length, InterruptCheck interrupted,
               bool nonblocking)
{
    const auto* source = static_cast<const uint8_t*>(buffer);
    uint64_t total = 0;
    while (total < length)
    {
        const uint64_t piece = length - total < AtomicSize ? length - total : AtomicSize;
        const uint64_t flags = pipe->lock.LockIrqSave();
        while (pipe->readers > 0 && Capacity - pipe->length < piece)
        {
            if (nonblocking || Interrupted(interrupted))
            {
                pipe->lock.UnlockIrqRestore(flags);
                if (total > 0)
                {
                    return total;
                }
                return nonblocking ? User::SyscallErrorWouldBlock : User::SyscallErrorInterrupted;
            }
            if (pipe->write_revoked)
            {
                pipe->lock.UnlockIrqRestore(flags);
                return total > 0 ? total : User::SyscallErrorBadDescriptor;
            }
            Scheduler::WaitOn(pipe->writable, pipe->lock);
        }
        if (pipe->readers == 0)
        {
            pipe->lock.UnlockIrqRestore(flags);
            return total > 0 ? total : User::SyscallErrorBrokenPipe;
        }
        for (uint64_t index = 0; index < piece; ++index)
        {
            pipe->data[(pipe->start + pipe->length + index) % Capacity] = source[total + index];
        }
        pipe->length += piece;
        total += piece;
        pipe->lock.UnlockIrqRestore(flags);
        Scheduler::WakeAll(pipe->readable);
        Poll::Notify();
    }
    return total;
}

uint64_t Buffered(Pipe* pipe)
{
    Sync::SpinLockGuard guard(pipe->lock);
    return pipe->length;
}

int16_t PollEvents(Pipe* pipe, bool write_end)
{
    Sync::SpinLockGuard guard(pipe->lock);
    if (write_end)
    {
        if (pipe->readers == 0)
        {
            return User::PollError;
        }
        return Capacity - pipe->length >= AtomicSize ? User::PollWritable : 0;
    }
    int16_t events = pipe->length != 0 ? User::PollReadable : 0;
    if (pipe->writers == 0)
    {
        events = static_cast<int16_t>(events | User::PollHangUp);
    }
    return events;
}

} // namespace FeatherOS::Pipes
