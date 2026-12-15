#include "streams.h"

#include "kernel/poll.h"
#include "kernel/scheduler.h"
#include "kernel/sync/spinlock.h"
#include "kernel/time/timer.h"

#include <atomic>

namespace FeatherOS::Audio::Streams
{
namespace
{

Mixer mixer;
std::atomic<void (*)()> player_wake = nullptr;
Sync::SpinLock wait_lock;
Scheduler::WaitQueue played;

void WakePlayer()
{
    void (*wake)() = player_wake.load(std::memory_order_acquire);
    if (wake != nullptr)
    {
        wake();
    }
}

bool Interrupted(Pipes::InterruptCheck interrupted)
{
    return interrupted != nullptr && interrupted();
}

// Waits for the player's next period; the deadline covers a wake-up that came before the wait.
void WaitForPlayer()
{
    const uint64_t flags = wait_lock.LockIrqSave();
    Scheduler::WaitOn(played, wait_lock, Time::TickCount() + 2);
    wait_lock.UnlockIrqRestore(flags);
}

} // namespace

Mixer& SharedMixer()
{
    return mixer;
}

void SetPlayer(void (*wake)())
{
    player_wake.store(wake, std::memory_order_release);
}

bool Present()
{
    return player_wake.load(std::memory_order_acquire) != nullptr;
}

uint64_t Open()
{
    if (!Present())
    {
        return User::SyscallErrorNoDevice;
    }
    const int32_t stream = mixer.Open();
    return stream < 0 ? User::SyscallErrorBusy : static_cast<uint64_t>(stream);
}

void Close(int32_t stream)
{
    mixer.CloseWhenDrained(stream);
    WakePlayer();
}

uint64_t Write(int32_t stream, const void* buffer, uint64_t length,
               Pipes::InterruptCheck interrupted, bool nonblocking)
{
    if (length < FrameBytes)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const auto* bytes = static_cast<const uint8_t*>(buffer);
    uint64_t total = 0;
    while (length - total >= FrameBytes)
    {
        const uint64_t left = length - total;
        const uint32_t taken =
            mixer.Write(stream, bytes + total,
                        left < StreamRingBytes ? static_cast<uint32_t>(left) : StreamRingBytes);
        if (taken != 0)
        {
            total += taken;
            WakePlayer();
            continue;
        }
        if (nonblocking || Interrupted(interrupted))
        {
            break;
        }
        WaitForPlayer();
    }
    if (total != 0)
    {
        return total;
    }
    return nonblocking ? User::SyscallErrorWouldBlock : User::SyscallErrorInterrupted;
}

int16_t PollEvents(int32_t stream)
{
    return mixer.Free(stream) >= FrameBytes ? User::PollWritable : 0;
}

uint64_t Control(int32_t stream, uint64_t request, uint64_t argument, User::AudioInfo* info,
                 Pipes::InterruptCheck interrupted)
{
    switch (request)
    {
    case User::AudioGetInfo:
        *info = {SampleRate,
                 Channels,
                 PeriodFrames,
                 mixer.StreamVolume(stream),
                 mixer.Master(),
                 mixer.Muted() ? 1U : 0U,
                 mixer.Underruns(stream),
                 mixer.TotalUnderruns()};
        return 0;
    case User::AudioSetStreamVolume:
        return mixer.SetStreamVolume(stream, static_cast<uint32_t>(argument))
                   ? 0
                   : User::SyscallErrorInvalidArgument;
    case User::AudioGetMaster:
        return mixer.Master() | (mixer.Muted() ? User::AudioMuted : 0);
    case User::AudioSetMaster:
        if ((argument & ~(User::AudioMuted | 0xFFULL)) != 0 ||
            (argument & 0xFFULL) > User::AudioMaximumVolume)
        {
            return User::SyscallErrorInvalidArgument;
        }
        mixer.SetMaster(static_cast<uint32_t>(argument & 0xFFULL));
        mixer.SetMuted((argument & User::AudioMuted) != 0);
        return 0;
    case User::AudioDrain:
        if (argument != 0)
        {
            return User::SyscallErrorInvalidArgument;
        }
        mixer.BeginDrain(stream);
        WakePlayer();
        while (mixer.Queued(stream) != 0)
        {
            if (Interrupted(interrupted))
            {
                return User::SyscallErrorInterrupted;
            }
            WaitForPlayer();
        }
        return 0;
    default:
        return User::SyscallErrorInvalidArgument;
    }
}

void Played()
{
    Scheduler::WakeAll(played);
    Poll::Notify();
}

} // namespace FeatherOS::Audio::Streams
