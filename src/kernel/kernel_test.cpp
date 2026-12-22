#include "kernel_test.h"

#include "fs/partition.h"
#include "kernel/arch/cpu_features.h"
#include "kernel/arch/fine_counter.h"
#include "kernel/arch/interrupts.h"
#include "kernel/arch/msi.h"
#include "kernel/arch/pci.h"
#include "kernel/arch/serial.h"
#include "kernel/console.h"
#include "kernel/cpu.h"
#include "kernel/exception.h"
#include "kernel/filesystem/drivers.h"
#include "kernel/filesystem/initramfs.h"
#include "kernel/filesystem/procfs.h"
#include "kernel/filesystem/vfs.h"
#include "kernel/input/input.h"
#include "kernel/memory/device_memory.h"
#include "kernel/memory/dma.h"
#include "kernel/memory/heap.h"
#include "kernel/memory/kernel_stack.h"
#include "kernel/memory/page_allocator.h"
#include "kernel/memory/virtual_memory.h"
#include "kernel/network/interface.h"
#include "kernel/network/neighbor_discovery.h"
#include "kernel/panic.h"
#include "kernel/pci/msi.h"
#include "kernel/pci/pci.h"
#include "kernel/process.h"
#include "kernel/scheduler.h"
#include "kernel/smp.h"
#include "kernel/sync/spinlock.h"
#include "kernel/storage/block_device.h"
#include "kernel/storage/core_block_device.h"
#include "kernel/storage/disk.h"
#include "kernel/storage/ahci/port.h"
#include "kernel/storage/nvme/controller.h"
#include "kernel/storage/nvme/namespace.h"
#include "kernel/storage/page_cache.h"
#include "kernel/storage/page_cache.h"
#include "kernel/string/format.h"
#include "kernel/string/memory_functions.h"
#include "kernel/terminal/terminal.h"
#include "kernel/time/timer.h"

#if defined(ARCH_x86_64)
#include "kernel/arch/x86_64/interrupts.h"
#elif defined(ARCH_aarch64)
#include "kernel/arch/aarch64/interrupts.h"
#endif

#include <atomic>
#include <stdint.h>

extern "C" void FeatherOSMemoryTestWriteProtected(volatile uint8_t* address, uint8_t value);
extern "C" void FeatherOSMemoryTestReadUnmapped(volatile uint8_t* address);
extern "C" void FeatherOSMemoryTestExecuteNonExecutable(void* address);
extern "C" uint8_t FeatherOSMemoryTestWriteFault[];
extern "C" uint8_t FeatherOSMemoryTestWriteResume[];
extern "C" uint8_t FeatherOSMemoryTestReadFault[];
extern "C" uint8_t FeatherOSMemoryTestReadResume[];
extern "C" uint8_t FeatherOSMemoryTestExecuteResume[];

#if defined(ARCH_x86_64)
asm(".section .text\n"
    ".global FeatherOSMemoryTestWriteProtected\n"
    ".type FeatherOSMemoryTestWriteProtected,@function\n"
    "FeatherOSMemoryTestWriteProtected:\n"
    ".global FeatherOSMemoryTestWriteFault\n"
    "FeatherOSMemoryTestWriteFault:\n"
    "movb %sil, (%rdi)\n"
    ".global FeatherOSMemoryTestWriteResume\n"
    "FeatherOSMemoryTestWriteResume:\n"
    "ret\n"
    ".size FeatherOSMemoryTestWriteProtected, .-FeatherOSMemoryTestWriteProtected\n"
    ".global FeatherOSMemoryTestReadUnmapped\n"
    ".type FeatherOSMemoryTestReadUnmapped,@function\n"
    "FeatherOSMemoryTestReadUnmapped:\n"
    ".global FeatherOSMemoryTestReadFault\n"
    "FeatherOSMemoryTestReadFault:\n"
    "movb (%rdi), %al\n"
    ".global FeatherOSMemoryTestReadResume\n"
    "FeatherOSMemoryTestReadResume:\n"
    "ret\n"
    ".size FeatherOSMemoryTestReadUnmapped, .-FeatherOSMemoryTestReadUnmapped\n");
asm(".section .text\n"
    ".global FeatherOSMemoryTestExecuteNonExecutable\n"
    ".type FeatherOSMemoryTestExecuteNonExecutable,@function\n"
    "FeatherOSMemoryTestExecuteNonExecutable:\n"
    "call *%rdi\n"
    ".global FeatherOSMemoryTestExecuteResume\n"
    "FeatherOSMemoryTestExecuteResume:\n"
    "addq $8, %rsp\n"
    "ret\n"
    ".size FeatherOSMemoryTestExecuteNonExecutable, .-FeatherOSMemoryTestExecuteNonExecutable\n");
#elif defined(ARCH_aarch64)
asm(".section .text\n"
    ".global FeatherOSMemoryTestWriteProtected\n"
    ".type FeatherOSMemoryTestWriteProtected,%function\n"
    "FeatherOSMemoryTestWriteProtected:\n"
    ".global FeatherOSMemoryTestWriteFault\n"
    "FeatherOSMemoryTestWriteFault:\n"
    "strb w1, [x0]\n"
    ".global FeatherOSMemoryTestWriteResume\n"
    "FeatherOSMemoryTestWriteResume:\n"
    "ret\n"
    ".size FeatherOSMemoryTestWriteProtected, .-FeatherOSMemoryTestWriteProtected\n"
    ".global FeatherOSMemoryTestReadUnmapped\n"
    ".type FeatherOSMemoryTestReadUnmapped,%function\n"
    "FeatherOSMemoryTestReadUnmapped:\n"
    ".global FeatherOSMemoryTestReadFault\n"
    "FeatherOSMemoryTestReadFault:\n"
    "ldrb w2, [x0]\n"
    ".global FeatherOSMemoryTestReadResume\n"
    "FeatherOSMemoryTestReadResume:\n"
    "ret\n"
    ".size FeatherOSMemoryTestReadUnmapped, .-FeatherOSMemoryTestReadUnmapped\n");
asm(".section .text\n"
    ".global FeatherOSMemoryTestExecuteNonExecutable\n"
    ".type FeatherOSMemoryTestExecuteNonExecutable,%function\n"
    "FeatherOSMemoryTestExecuteNonExecutable:\n"
    "stp x29, x30, [sp, #-16]!\n"
    "blr x0\n"
    ".global FeatherOSMemoryTestExecuteResume\n"
    "FeatherOSMemoryTestExecuteResume:\n"
    "ldp x29, x30, [sp], #16\n"
    "ret\n"
    ".size FeatherOSMemoryTestExecuteNonExecutable, .-FeatherOSMemoryTestExecuteNonExecutable\n");
#endif

namespace
{

enum class ExpectedMemoryFault : uint8_t
{
    None,
    WriteToReadOnly,
    ReadFromUnmapped,
    ExecuteFromNonExecutable,
};

constexpr uint64_t TestVirtualAddress = 0xFFFFFE0000000000;
ExpectedMemoryFault expected_memory_fault = ExpectedMemoryFault::None;
uint64_t expected_fault_address = 0;
uint64_t recovered_memory_fault_count = 0;

bool RecoverExpectedMemoryFault(FeatherOS::ExceptionReport* report)
{
    if (report == nullptr || report->fault_address != expected_fault_address)
    {
        return false;
    }

    if (expected_memory_fault == ExpectedMemoryFault::WriteToReadOnly &&
        report->instruction_pointer == reinterpret_cast<uint64_t>(FeatherOSMemoryTestWriteFault))
    {
#if defined(ARCH_x86_64)
        if (report->architecture != FeatherOS::ExceptionArchitecture::X86_64 ||
            report->vector != 14 || (report->error_code & 0x3) != 0x3)
        {
            return false;
        }
        report->instruction_pointer = reinterpret_cast<uint64_t>(FeatherOSMemoryTestWriteResume);
#elif defined(ARCH_aarch64)
        if (report->architecture != FeatherOS::ExceptionArchitecture::AArch64 ||
            report->vector != 0x25 || (report->syndrome & 0x3F) != 0x0F ||
            (report->syndrome & (1U << 6)) == 0)
        {
            return false;
        }
        report->instruction_pointer = reinterpret_cast<uint64_t>(FeatherOSMemoryTestWriteResume);
#endif
    }
    else if (expected_memory_fault == ExpectedMemoryFault::ReadFromUnmapped &&
             report->instruction_pointer ==
                 reinterpret_cast<uint64_t>(FeatherOSMemoryTestReadFault))
    {
#if defined(ARCH_x86_64)
        if (report->architecture != FeatherOS::ExceptionArchitecture::X86_64 ||
            report->vector != 14 || (report->error_code & 0x3) != 0)
        {
            return false;
        }
        report->instruction_pointer = reinterpret_cast<uint64_t>(FeatherOSMemoryTestReadResume);
#elif defined(ARCH_aarch64)
        if (report->architecture != FeatherOS::ExceptionArchitecture::AArch64 ||
            report->vector != 0x25 || (report->syndrome & 0x3F) != 0x07 ||
            (report->syndrome & (1U << 6)) != 0)
        {
            return false;
        }
        report->instruction_pointer = reinterpret_cast<uint64_t>(FeatherOSMemoryTestReadResume);
#endif
    }
    else if (expected_memory_fault == ExpectedMemoryFault::ExecuteFromNonExecutable &&
             report->instruction_pointer == TestVirtualAddress)
    {
#if defined(ARCH_x86_64)
        if (report->architecture != FeatherOS::ExceptionArchitecture::X86_64 ||
            report->vector != 14 || (report->error_code & 0x13) != 0x11)
        {
            return false;
        }
        report->instruction_pointer = reinterpret_cast<uint64_t>(FeatherOSMemoryTestExecuteResume);
#elif defined(ARCH_aarch64)
        if (report->architecture != FeatherOS::ExceptionArchitecture::AArch64 ||
            report->vector != 0x21 || (report->syndrome & 0x3F) != 0x0F)
        {
            return false;
        }
        report->instruction_pointer = reinterpret_cast<uint64_t>(FeatherOSMemoryTestExecuteResume);
#endif
    }
    else
    {
        return false;
    }

    ++recovered_memory_fault_count;
    return true;
}

} // namespace

#if defined(ARCH_aarch64)
namespace
{

volatile uint64_t gic_interrupt_count = 0;

void OnGicInterrupt()
{
    gic_interrupt_count = gic_interrupt_count + 1;
}

} // namespace
#elif defined(ARCH_x86_64)
namespace
{

volatile uint64_t pit_interrupt_count = 0;

void OnPitInterrupt()
{
    pit_interrupt_count = pit_interrupt_count + 1;
}

} // namespace
#endif

namespace FeatherOS::KernelTest
{
namespace
{

void CheckFineClock()
{
    uint64_t previous = Time::MonotonicNanoseconds();
    for (uint32_t reading = 0; reading < 1000; ++reading)
    {
        const uint64_t current = Time::MonotonicNanoseconds();
        if (current < previous)
        {
            Panic("The fine clock went backward");
        }
        previous = current;
    }
    // About a millisecond of work, which only a clock finer than a tick can see.
    const uint64_t first = Time::MonotonicNanoseconds();
    volatile uint64_t work = 0;
    for (uint64_t step = 0; step < 20000; ++step)
    {
        work = work + step;
    }
    const uint64_t second = Time::MonotonicNanoseconds();
    if (second <= first || second - first >= 10000000)
    {
        Panic("The fine clock does not resolve a fraction of a tick");
    }
    const uint64_t uptime_before = Time::UptimeMilliseconds();
    const uint64_t fine_milliseconds = Time::MonotonicNanoseconds() / 1000000;
    const uint64_t uptime_after = Time::UptimeMilliseconds();
    if (fine_milliseconds + 10 <= uptime_before || fine_milliseconds >= uptime_after + 10)
    {
        Panic("The fine clock disagrees with the uptime");
    }
    Serial::Write("KERN/TIMER: fine clock passed\n");
}

void RunTimerTests(const void* device_tree)
{
    if (!Time::InitializeTimer(100, device_tree))
    {
        Panic("Periodic timer initialization failed");
    }
    uint64_t previous_tick = Time::TickCount();
    const uint64_t start_tick = previous_tick;
    for (uint32_t tick = 0; tick < 5; ++tick)
    {
        Time::WaitForNextTick();
        const uint64_t current_tick = Time::TickCount();
        if (current_tick <= previous_tick)
        {
            Panic("Timer ticks did not increase");
        }
        previous_tick = current_tick;
    }
    CheckFineClock();
    Time::StopTimer();
    if (previous_tick - start_tick < 5)
    {
        Panic("Timer lost periodic ticks");
    }
    Serial::Write("KERN/TIMER: periodic ticks passed\n");
}

} // namespace
} // namespace FeatherOS::KernelTest

namespace FeatherOS::KernelTest
{

namespace
{

uint32_t scheduler_sequence = 0;
volatile uint64_t preemption_progress[2] = {};
constinit Sync::SpinLock blocking_test_lock;
constinit Scheduler::WaitQueue blocking_test_queue;
constinit Scheduler::WaitQueue timeout_test_queue;
bool blocking_test_signaled GUARDED_BY(blocking_test_lock) = false;

uint64_t FirstCooperativeTask(void*)
{
    scheduler_sequence = scheduler_sequence * 10 + 1;
    if (!Scheduler::Yield())
    {
        Panic("First cooperative task did not yield");
    }
    scheduler_sequence = scheduler_sequence * 10 + 3;
    return 17;
}

uint64_t SecondCooperativeTask(void*)
{
    scheduler_sequence = scheduler_sequence * 10 + 2;
    if (!Scheduler::Yield())
    {
        Panic("Second cooperative task did not yield");
    }
    scheduler_sequence = scheduler_sequence * 10 + 4;
    return 29;
}

uint64_t ReusedCooperativeTask(void*)
{
    scheduler_sequence = scheduler_sequence * 10 + 5;
    return 41;
}

uint64_t FirstPreemptedTask(void*)
{
    while (preemption_progress[1] == 0)
    {
        preemption_progress[0] = preemption_progress[0] + 1;
    }
    return 53;
}

uint64_t SecondPreemptedTask(void*)
{
    do
    {
        preemption_progress[1] = preemption_progress[1] + 1;
    } while (preemption_progress[0] == 0);
    return 67;
}

uint64_t BlockedWaiterTask(void*)
{
    const uint64_t flags = blocking_test_lock.LockIrqSave();
    while (!blocking_test_signaled)
    {
        Scheduler::WaitOn(blocking_test_queue, blocking_test_lock);
    }
    blocking_test_lock.UnlockIrqRestore(flags);
    scheduler_sequence = scheduler_sequence * 10 + 7;
    return 71;
}

uint64_t SignalingTask(void*)
{
    scheduler_sequence = scheduler_sequence * 10 + 6;
    const uint64_t flags = blocking_test_lock.LockIrqSave();
    blocking_test_signaled = true;
    Scheduler::WakeAll(blocking_test_queue);
    blocking_test_lock.UnlockIrqRestore(flags);
    return 83;
}

uint64_t SleepingTask(void*)
{
    const uint64_t start = Time::TickCount();
    if (!Scheduler::SleepUntil(start + 5))
    {
        return UINT64_MAX;
    }
    return Time::TickCount() - start;
}

uint64_t TimedWaiterTask(void*)
{
    // Nothing wakes this queue; only the deadline ends the wait.
    const uint64_t flags = blocking_test_lock.LockIrqSave();
    const uint64_t start = Time::TickCount();
    Scheduler::WaitOn(timeout_test_queue, blocking_test_lock, start + 3);
    const uint64_t elapsed = Time::TickCount() - start;
    blocking_test_lock.UnlockIrqRestore(flags);
    return elapsed;
}

bool RunAndReap(Scheduler::TaskEntry entry, uint64_t* exit_status)
{
    Scheduler::TaskId task;
    return Scheduler::CreateTask(entry, nullptr, &task) && Scheduler::Wait(task, exit_status) &&
           Scheduler::ReapTask(task);
}

constexpr uint64_t WakeTokenFarDeadline = 50;
constexpr uint64_t WakeTokenNearDeadline = 3;

// A wake-up posted to a running task is kept for its next block, then used up. The first block must
// return at once, the second must last its full time.
uint64_t TokenWaitOnTask(void*)
{
    Scheduler::WakeTask(Scheduler::CurrentTaskId());
    const uint64_t flags = blocking_test_lock.LockIrqSave();
    uint64_t start = Time::TickCount();
    Scheduler::WaitOn(timeout_test_queue, blocking_test_lock, start + WakeTokenFarDeadline);
    const uint64_t early = Time::TickCount() - start;
    start = Time::TickCount();
    Scheduler::WaitOn(timeout_test_queue, blocking_test_lock, start + WakeTokenNearDeadline);
    const uint64_t full = Time::TickCount() - start;
    blocking_test_lock.UnlockIrqRestore(flags);
    return early < WakeTokenFarDeadline && full >= WakeTokenNearDeadline ? 0 : 1;
}

uint64_t TokenSleepTask(void*)
{
    Scheduler::WakeTask(Scheduler::CurrentTaskId());
    uint64_t start = Time::TickCount();
    Scheduler::SleepUntil(start + WakeTokenFarDeadline);
    const uint64_t early = Time::TickCount() - start;
    start = Time::TickCount();
    Scheduler::SleepUntil(start + WakeTokenNearDeadline);
    const uint64_t full = Time::TickCount() - start;
    return early < WakeTokenFarDeadline && full >= WakeTokenNearDeadline ? 0 : 1;
}

uint64_t ReadyTokenTask(void*)
{
    const uint64_t flags = blocking_test_lock.LockIrqSave();
    const uint64_t start = Time::TickCount();
    Scheduler::WaitOn(timeout_test_queue, blocking_test_lock, start + WakeTokenFarDeadline);
    const uint64_t early = Time::TickCount() - start;
    blocking_test_lock.UnlockIrqRestore(flags);
    return early < WakeTokenFarDeadline ? 0 : 1;
}

uint64_t ShortSleepTask(void*)
{
    Scheduler::SleepUntil(Time::TickCount() + 2);
    return 0;
}

// Blocking in Scheduler::Wait uses up a wake-up posted before it.
uint64_t TokenUsedByWaitTask(void*)
{
    Scheduler::WakeTask(Scheduler::CurrentTaskId());
    Scheduler::TaskId child;
    if (!Scheduler::CreateTask(ShortSleepTask, nullptr, &child) ||
        !Scheduler::Wait(child, nullptr) || !Scheduler::ReapTask(child))
    {
        return 1;
    }
    const uint64_t flags = blocking_test_lock.LockIrqSave();
    const uint64_t start = Time::TickCount();
    Scheduler::WaitOn(timeout_test_queue, blocking_test_lock, start + WakeTokenNearDeadline);
    const uint64_t full = Time::TickCount() - start;
    blocking_test_lock.UnlockIrqRestore(flags);
    return full >= WakeTokenNearDeadline ? 0 : 1;
}

uint64_t UntimedWaiterTask(void*)
{
    const uint64_t flags = blocking_test_lock.LockIrqSave();
    Scheduler::WaitOn(timeout_test_queue, blocking_test_lock);
    blocking_test_lock.UnlockIrqRestore(flags);
    return 0;
}

void RunWakeTokenTests()
{
    uint64_t status = 1;
    if (!RunAndReap(TokenWaitOnTask, &status) || status != 0)
    {
        Panic("R3-04: a wake-up posted before WaitOn was lost or outlived one wait");
    }
    if (!RunAndReap(TokenSleepTask, &status) || status != 0)
    {
        Panic("R3-04: a wake-up posted before SleepUntil was lost or outlived one sleep");
    }

    Scheduler::TaskId ready_task;
    if (!Scheduler::CreateTask(ReadyTokenTask, nullptr, &ready_task) ||
        Scheduler::GetState(ready_task) != Scheduler::TaskState::Ready)
    {
        Panic("Could not create the ready wake-up test task");
    }
    Scheduler::WakeTask(ready_task);
    if (!Scheduler::Wait(ready_task, &status) || !Scheduler::ReapTask(ready_task) || status != 0)
    {
        Panic("R3-04: a wake-up posted to a ready task was lost");
    }

    if (!RunAndReap(TokenUsedByWaitTask, &status) || status != 0)
    {
        Panic("R3-04: a wake-up outlived the Scheduler::Wait that blocked");
    }

    Scheduler::TaskId blocked_task;
    if (!Scheduler::CreateTask(UntimedWaiterTask, nullptr, &blocked_task))
    {
        Panic("Could not create the blocked wake-up test task");
    }
    for (uint32_t yields = 0; Scheduler::GetState(blocked_task) != Scheduler::TaskState::Blocked;
         ++yields)
    {
        if (yields > 1000)
        {
            Panic("The blocked wake-up test task never blocked");
        }
        Scheduler::Yield();
    }
    Scheduler::WakeTask(blocked_task);
    if (!Scheduler::Wait(blocked_task, &status) || !Scheduler::ReapTask(blocked_task))
    {
        Panic("WakeTask did not end a blocked wait");
    }
}

void RunBlockingTests(const void* platform_data)
{
    Scheduler::TaskId waiter_task;
    Scheduler::TaskId signaling_task;
    uint64_t waiter_status = 0;
    uint64_t signaling_status = 0;
    scheduler_sequence = 0;
    {
        Sync::SpinLockGuard guard(blocking_test_lock);
        blocking_test_signaled = false;
    }
    if (!Scheduler::CreateTask(BlockedWaiterTask, nullptr, &waiter_task) ||
        !Scheduler::CreateTask(SignalingTask, nullptr, &signaling_task) ||
        !Scheduler::Wait(waiter_task, &waiter_status) ||
        !Scheduler::Wait(signaling_task, &signaling_status) || !Scheduler::ReapTask(waiter_task) ||
        !Scheduler::ReapTask(signaling_task) || scheduler_sequence != 67 || waiter_status != 71 ||
        signaling_status != 83)
    {
        Panic("Wait-queue blocking and wakeup test failed");
    }

    // Exercises the idle task: nothing is ready until a tick.
    if (!Time::InitializeTimer(100, platform_data))
    {
        Panic("Could not initialize timer for scheduler sleep test");
    }
    uint64_t slept_ticks = 0;
    uint64_t waited_ticks = 0;
    const bool sleep_finished = RunAndReap(SleepingTask, &slept_ticks);
    const bool timed_wait_finished = RunAndReap(TimedWaiterTask, &waited_ticks);
    RunWakeTokenTests();
    Time::StopTimer();
    if (!sleep_finished || slept_ticks < 5 || slept_ticks > 50 || !timed_wait_finished ||
        waited_ticks < 3 || waited_ticks > 50)
    {
        Panic("Scheduler sleep or wait timeout test failed");
    }
}

uint64_t PriorityTask(void* context)
{
    scheduler_sequence =
        scheduler_sequence * 10 + static_cast<uint32_t>(reinterpret_cast<uintptr_t>(context));
    return 0;
}

void RunPriorityTests()
{
    // Only the boot CPU schedules here, so the order is deterministic.
    constexpr Scheduler::TaskPriority Priorities[] = {
        Scheduler::TaskPriority::Low,
        Scheduler::TaskPriority::Normal,
        Scheduler::TaskPriority::High,
    };
    Scheduler::TaskId task_ids[3];
    scheduler_sequence = 0;
    for (uint64_t index = 0; index < 3; ++index)
    {
        if (!Scheduler::CreateTask(PriorityTask, reinterpret_cast<void*>(index + 1),
                                   &task_ids[index]) ||
            !Scheduler::SetPriority(task_ids[index], Priorities[index]))
        {
            Panic("Could not create priority test task");
        }
    }
    for (const Scheduler::TaskId task_id : task_ids)
    {
        if (!Scheduler::Wait(task_id, nullptr) || !Scheduler::ReapTask(task_id))
        {
            Panic("Priority test task did not finish");
        }
    }
    if (scheduler_sequence != 321)
    {
        Panic("Higher-priority tasks did not run first");
    }
}

uint64_t ScalingTask(void* context)
{
    Scheduler::Yield();
    return reinterpret_cast<uint64_t>(context);
}

void RunTaskScalingTests()
{
    constexpr uint64_t TaskCount = 12;
    constexpr uint32_t Rounds = 3;
    uint64_t free_frames_after_first_round = 0;
    for (uint32_t round = 0; round < Rounds; ++round)
    {
        Scheduler::TaskId task_ids[TaskCount];
        for (uint64_t index = 0; index < TaskCount; ++index)
        {
            if (!Scheduler::CreateTask(ScalingTask, reinterpret_cast<void*>(index),
                                       &task_ids[index]))
            {
                Panic("Could not create more than the old fixed number of tasks");
            }
        }
        for (uint64_t index = 0; index < TaskCount; ++index)
        {
            uint64_t exit_status;
            if (!Scheduler::Wait(task_ids[index], &exit_status) || exit_status != index ||
                !Scheduler::ReapTask(task_ids[index]))
            {
                Panic("Dynamically allocated task did not finish");
            }
        }
        // Later rounds reuse the pooled stacks and freed heap blocks, so no frames go missing.
        Memory::PageAllocatorStats stats;
        if (!Memory::GetPageAllocatorStats(&stats))
        {
            Panic("Page allocator stats unavailable");
        }
        if (round == 0)
        {
            free_frames_after_first_round = stats.free_frames;
        }
        else if (stats.free_frames != free_frames_after_first_round)
        {
            Panic("Creating and reaping tasks leaked page frames");
        }
    }
}

void RunSchedulerTests(const void* platform_data)
{
    Scheduler::TaskId first_task;
    Scheduler::TaskId second_task;
    Scheduler::TaskId reused_task;
    uint64_t first_exit_status;
    uint64_t second_exit_status;
    uint64_t reused_exit_status;
    scheduler_sequence = 0;
    if (!Scheduler::Initialize() ||
        !Scheduler::CreateTask(FirstCooperativeTask, nullptr, &first_task) ||
        !Scheduler::CreateTask(SecondCooperativeTask, nullptr, &second_task) ||
        Scheduler::Wait(0, nullptr) || Scheduler::ReapTask(first_task) ||
        !Scheduler::Wait(first_task, &first_exit_status) ||
        !Scheduler::Wait(second_task, &second_exit_status))
    {
        Panic("Cooperative scheduler setup or dispatch failed");
    }
    if (scheduler_sequence != 1234 || first_exit_status != 17 || second_exit_status != 29 ||
        Scheduler::GetState(first_task) != Scheduler::TaskState::Complete ||
        Scheduler::GetState(second_task) != Scheduler::TaskState::Complete ||
        !Scheduler::ReapTask(first_task) || !Scheduler::ReapTask(second_task) ||
        Scheduler::GetState(first_task) != Scheduler::TaskState::Empty ||
        Scheduler::ReapTask(first_task) ||
        !Scheduler::CreateTask(ReusedCooperativeTask, nullptr, &reused_task) ||
        reused_task == first_task || !Scheduler::Wait(reused_task, &reused_exit_status) ||
        reused_exit_status != 41 || scheduler_sequence != 12345 ||
        !Scheduler::ReapTask(reused_task) || Scheduler::Yield())
    {
        Panic("Cooperative wait, exit, or reap behavior is incorrect");
    }

    Scheduler::TaskId first_preempted_task;
    Scheduler::TaskId second_preempted_task;
    uint64_t first_preempted_status;
    uint64_t second_preempted_status;
    preemption_progress[0] = 0;
    preemption_progress[1] = 0;
    if (!Time::InitializeTimer(100, platform_data))
    {
        Panic("Could not initialize timer for scheduler preemption test");
    }
    Scheduler::EnablePreemption();
    const bool preemption_tasks_created =
        Scheduler::CreateTask(FirstPreemptedTask, nullptr, &first_preempted_task) &&
        Scheduler::CreateTask(SecondPreemptedTask, nullptr, &second_preempted_task);
    const bool preemption_tasks_finished =
        preemption_tasks_created &&
        Scheduler::Wait(first_preempted_task, &first_preempted_status) &&
        Scheduler::Wait(second_preempted_task, &second_preempted_status);
    Scheduler::DisablePreemption();
    Time::StopTimer();
    if (!preemption_tasks_finished || first_preempted_status != 53 ||
        second_preempted_status != 67 || preemption_progress[0] == 0 ||
        preemption_progress[1] == 0 || !Scheduler::ReapTask(first_preempted_task) ||
        !Scheduler::ReapTask(second_preempted_task))
    {
        Panic("Timer-driven task preemption test failed");
    }
    RunBlockingTests(platform_data);
    RunTaskScalingTests();
    RunPriorityTests();
    Serial::Write(
        "KERN/SCHEDULER: preemption, wait, exit, reap, blocking, early wake-ups, sleep, and "
        "priorities passed\n");
}

} // namespace

namespace
{

void RunMemoryTests()
{
    char formatted[64];
    const char expected_format[] = "heap=42, string=typed, enabled=true, bytes=1234567890123, {ok}";
    if (!String::FormatTo(formatted, sizeof(formatted),
                          "heap={}, string={}, enabled={}, bytes={}, {{ok}}", 42U, "typed", true,
                          static_cast<uint64_t>(1234567890123ULL)))
    {
        Panic("String format failed");
    }
    size_t formatted_index = 0;
    while (expected_format[formatted_index] != '\0' &&
           formatted[formatted_index] == expected_format[formatted_index])
    {
        ++formatted_index;
    }
    if (expected_format[formatted_index] != '\0' || formatted[formatted_index] != '\0')
    {
        Panic("String format test failed");
    }
    if (String::FormatTo(formatted, sizeof(formatted), "missing {}") ||
        String::FormatTo(formatted, sizeof(formatted), "{}", 1U, 2U))
    {
        Panic("String format argument-count test failed");
    }

    void* c_allocation = malloc(37);
    if (c_allocation == nullptr || reinterpret_cast<uintptr_t>(c_allocation) % 16 != 0)
    {
        Panic("malloc alignment/allocation test failed");
    }
    static_cast<uint8_t*>(c_allocation)[0] = 0x5A;
    if (static_cast<uint8_t*>(c_allocation)[0] != 0x5A || !Memory::Deallocate(c_allocation) ||
        Memory::Deallocate(c_allocation))
    {
        Panic("heap free/double-free test failed");
    }

    auto* zeroed = static_cast<uint32_t*>(calloc(8, sizeof(uint32_t)));
    if (zeroed == nullptr)
    {
        Panic("calloc allocation test failed");
    }
    for (size_t index = 0; index < 8; ++index)
    {
        if (zeroed[index] != 0)
        {
            Panic("calloc zeroing test failed");
        }
    }
    free(zeroed);
    if (calloc(SIZE_MAX, 2) != nullptr)
    {
        Panic("calloc overflow test failed");
    }

    auto* scalar = new uint64_t;
    *scalar = 0x123456789ABCDEF0;
    if (reinterpret_cast<uintptr_t>(scalar) % 16 != 0 || *scalar != 0x123456789ABCDEF0)
    {
        Panic("C++ scalar new test failed");
    }
    delete scalar;

    constexpr size_t large_allocation_size = 3 * Memory::PageSize + 37;
    auto* large = new uint8_t[large_allocation_size];
    large[0] = 0xA5;
    large[large_allocation_size - 1] = 0x5A;
    if (large[0] != 0xA5 || large[large_allocation_size - 1] != 0x5A)
    {
        Panic("multi-page C++ array allocation test failed");
    }
    delete[] large;

    Memory::PageAllocatorStats initial_stats;
    if (!Memory::GetPageAllocatorStats(&initial_stats) || initial_stats.free_frames < 2)
    {
        Panic("Page-frame allocator has fewer than two free frames");
    }

    uint64_t first_frame;
    uint64_t second_frame;
    if (!Memory::AllocatePageFrame(&first_frame) || !Memory::AllocatePageFrame(&second_frame) ||
        first_frame == second_frame || first_frame % Memory::PageSize != 0 ||
        second_frame % Memory::PageSize != 0)
    {
        Panic("Page-frame allocation test failed");
    }

    Memory::PageAllocatorStats allocated_stats;
    if (!Memory::GetPageAllocatorStats(&allocated_stats) ||
        allocated_stats.free_frames + 2 != initial_stats.free_frames ||
        Memory::FreePageFrame(first_frame + 1) || !Memory::FreePageFrame(first_frame) ||
        !Memory::FreePageFrame(second_frame) || Memory::FreePageFrame(first_frame))
    {
        Panic("Page-frame free/accounting test failed");
    }
    uint64_t reused_frame;
    if (!Memory::AllocatePageFrame(&reused_frame) || reused_frame != first_frame ||
        !Memory::FreePageFrame(reused_frame))
    {
        Panic("Page-frame reuse test failed");
    }

    uint64_t mapped_frame;
    uint64_t adjacent_frame;
    if (!Memory::AllocatePageFrame(&mapped_frame) || !Memory::AllocatePageFrame(&adjacent_frame) ||
        Memory::MapPage(TestVirtualAddress + 1, mapped_frame,
                        Memory::PageFlags::Read | Memory::PageFlags::Write) ||
        !Memory::MapPage(TestVirtualAddress, mapped_frame,
                         Memory::PageFlags::Read | Memory::PageFlags::Write) ||
        !Memory::MapPage(TestVirtualAddress + Memory::PageSize, adjacent_frame,
                         Memory::PageFlags::Read | Memory::PageFlags::Write) ||
        Memory::MapPage(TestVirtualAddress, mapped_frame,
                        Memory::PageFlags::Read | Memory::PageFlags::Write) ||
        Memory::UnmapPage(TestVirtualAddress + 1))
    {
        Panic("Virtual mapping test setup failed");
    }
    auto* mapped_value = reinterpret_cast<volatile uint64_t*>(TestVirtualAddress);
    auto* adjacent_value =
        reinterpret_cast<volatile uint64_t*>(TestVirtualAddress + Memory::PageSize);
    *mapped_value = 0xFEEDC0DE5A17B10C;
    *adjacent_value = 0xABCD12345678EF90;
    if (*mapped_value != 0xFEEDC0DE5A17B10C || *adjacent_value != 0xABCD12345678EF90 ||
        !Memory::UnmapPage(TestVirtualAddress) ||
        !Memory::UnmapPage(TestVirtualAddress + Memory::PageSize) ||
        Memory::UnmapPage(TestVirtualAddress))
    {
        Panic("Virtual mapping test failed");
    }

    recovered_memory_fault_count = 0;
    expected_fault_address = TestVirtualAddress;
    expected_memory_fault = ExpectedMemoryFault::ReadFromUnmapped;
    SetTestExceptionHandler(RecoverExpectedMemoryFault);
    FeatherOSMemoryTestReadUnmapped(reinterpret_cast<volatile uint8_t*>(TestVirtualAddress));
    SetTestExceptionHandler(nullptr);
    if (recovered_memory_fault_count != 1)
    {
        Panic("TLB invalidation after unmap failed");
    }

    if (!Memory::MapPage(TestVirtualAddress, mapped_frame, Memory::PageFlags::Read))
    {
        Panic("Read-only mapping setup failed");
    }
    const volatile uint64_t readable_value = *mapped_value;
    (void)readable_value;
    expected_fault_address = TestVirtualAddress;
    expected_memory_fault = ExpectedMemoryFault::WriteToReadOnly;
    SetTestExceptionHandler(RecoverExpectedMemoryFault);
    FeatherOSMemoryTestWriteProtected(reinterpret_cast<volatile uint8_t*>(TestVirtualAddress),
                                      0x5A);
    SetTestExceptionHandler(nullptr);
    if (recovered_memory_fault_count != 2 || !Memory::UnmapPage(TestVirtualAddress))
    {
        Panic("Read-only page fault test failed");
    }

    expected_fault_address = TestVirtualAddress + 2 * Memory::PageSize;
    expected_memory_fault = ExpectedMemoryFault::ReadFromUnmapped;
    SetTestExceptionHandler(RecoverExpectedMemoryFault);
    FeatherOSMemoryTestReadUnmapped(reinterpret_cast<volatile uint8_t*>(expected_fault_address));
    SetTestExceptionHandler(nullptr);
    if (recovered_memory_fault_count != 3 || Memory::UnmapPage(expected_fault_address))
    {
        Panic("Unmapped page fault test failed");
    }

    if (!Memory::MapPage(TestVirtualAddress, mapped_frame,
                         Memory::PageFlags::Read | Memory::PageFlags::Write))
    {
        Panic("Executable probe page setup failed");
    }
#if defined(ARCH_x86_64)
    *reinterpret_cast<volatile uint8_t*>(TestVirtualAddress) = 0xC3;
#elif defined(ARCH_aarch64)
    *reinterpret_cast<volatile uint32_t*>(TestVirtualAddress) = 0xD65F03C0;
#endif
    if (!Memory::UnmapPage(TestVirtualAddress) ||
        !Memory::MapPage(TestVirtualAddress, mapped_frame,
                         Memory::PageFlags::Read | Memory::PageFlags::Write))
    {
        Panic("Non-executable probe mapping failed");
    }
    expected_fault_address = TestVirtualAddress;
    expected_memory_fault = ExpectedMemoryFault::ExecuteFromNonExecutable;
    SetTestExceptionHandler(RecoverExpectedMemoryFault);
    FeatherOSMemoryTestExecuteNonExecutable(reinterpret_cast<void*>(TestVirtualAddress));
    SetTestExceptionHandler(nullptr);
    if (recovered_memory_fault_count != 4 || !Memory::UnmapPage(TestVirtualAddress) ||
        !Memory::FreePageFrame(mapped_frame) || !Memory::FreePageFrame(adjacent_frame))
    {
        Panic("Non-executable page fault test failed");
    }

#if defined(ARCH_x86_64)
    constexpr uint64_t user_test_address = 0x00400000;
#elif defined(ARCH_aarch64)
    constexpr uint64_t user_test_address = 0x0000400000000000;
#endif
    Memory::AddressSpace user_address_space{};
    Memory::PageAllocatorStats frames_before_user_space;
    if (!Memory::GetPageAllocatorStats(&frames_before_user_space))
    {
        Panic("Could not read allocator stats before user address-space test");
    }
    uint64_t user_frame;
    if (!Memory::CreateAddressSpace(&user_address_space) ||
        !Memory::AllocatePageFrame(&user_frame) ||
        !Memory::MapPage(user_address_space, user_test_address, user_frame,
                         Memory::PageFlags::Read | Memory::PageFlags::Write |
                             Memory::PageFlags::User) ||
        !Memory::ActivateAddressSpace(user_address_space))
    {
        Panic("User address-space setup failed");
    }
    // User page tables share nothing with the kernel's low mappings, so a user page can use
    // the address where the kernel's early UART identity map sits.
    constexpr uint64_t low_device_address = 0x09000000;
    uint64_t low_frame;
    if (!Memory::AllocatePageFrame(&low_frame) ||
        !Memory::MapPage(user_address_space, low_device_address, low_frame,
                         Memory::PageFlags::Read | Memory::PageFlags::User))
    {
        Panic("User page at a kernel identity-mapped address was rejected");
    }
    auto* user_value = reinterpret_cast<volatile uint64_t*>(user_test_address);
    uint64_t observed_user_value;
    {
        const Arch::CpuFeatures::UserAccessWindow user_access;
        *user_value = 0xA11CE55A1234FEDC;
        observed_user_value = *user_value;
    }
    if (Memory::DestroyAddressSpace(&user_address_space))
    {
        Panic("Active user address space was destroyed");
    }
    Memory::ActivateKernelAddressSpace();
    if (observed_user_value != 0xA11CE55A1234FEDC ||
        !Memory::DestroyAddressSpace(&user_address_space))
    {
        Panic("User address-space mapping or destruction test failed");
    }
    Memory::PageAllocatorStats frames_after_user_space;
    if (!Memory::GetPageAllocatorStats(&frames_after_user_space) ||
        frames_after_user_space.free_frames != frames_before_user_space.free_frames)
    {
        Panic("Destroying a user address space leaked page frames");
    }

    uint8_t* kernel_stack = Memory::AllocateKernelStack();
    if (kernel_stack == nullptr)
    {
        Panic("Kernel stack allocation failed");
    }
    kernel_stack[0] = 0x5A;
    kernel_stack[Memory::KernelStackSize - 1] = 0xA5;
    expected_fault_address = reinterpret_cast<uint64_t>(kernel_stack) - 1;
    expected_memory_fault = ExpectedMemoryFault::ReadFromUnmapped;
    SetTestExceptionHandler(RecoverExpectedMemoryFault);
    FeatherOSMemoryTestReadUnmapped(reinterpret_cast<volatile uint8_t*>(expected_fault_address));
    SetTestExceptionHandler(nullptr);
    Memory::FreeKernelStack(kernel_stack);
    if (recovered_memory_fault_count != 5 || Memory::AllocateKernelStack() != kernel_stack)
    {
        Panic("Kernel stack guard page or reuse test failed");
    }
    Serial::Write("KERN/MEMORY: tests passed\n");
}

} // namespace

namespace
{

constexpr uint32_t SmpTestTasks = 3;
constexpr uint64_t SmpCounterIterations = 20000;
constexpr uint64_t SmpStartTimeoutTicks = 200;

constinit Sync::SpinLock smp_counter_lock;
uint64_t smp_counter GUARDED_BY(smp_counter_lock) = 0;
std::atomic<uint32_t> smp_started_tasks = 0;
std::atomic<uint32_t> smp_concurrent_tasks = 0;
std::atomic<uint32_t> smp_cpus_seen = 0;

uint64_t SmpTask(void*)
{
    smp_cpus_seen.fetch_or(1U << Cpu::CurrentIndex(), std::memory_order_relaxed);
    smp_started_tasks.fetch_add(1U, std::memory_order_acq_rel);
    // Preemption is off, so every task is running at once only if each has its own CPU.
    const uint64_t deadline = Time::TickCount() + SmpStartTimeoutTicks;
    while (smp_started_tasks.load(std::memory_order_acquire) < SmpTestTasks &&
           Time::TickCount() < deadline)
    {
        Sync::CpuRelax();
    }
    if (smp_started_tasks.load(std::memory_order_acquire) == SmpTestTasks)
    {
        smp_concurrent_tasks.fetch_add(1U, std::memory_order_relaxed);
    }
    for (uint64_t iteration = 0; iteration < SmpCounterIterations; ++iteration)
    {
        Sync::SpinLockGuard guard(smp_counter_lock);
        ++smp_counter;
    }
    // Stay on the CPU across two of its timer ticks so the scheduler records it as busy.
    const uint32_t cpu = Cpu::CurrentIndex();
    const uint64_t busy_until = Time::CpuTickCount(cpu) + 2;
    while (Time::CpuTickCount(cpu) < busy_until)
    {
        Sync::CpuRelax();
    }
    return 0;
}

// W checks a condition and blocks; S, on another CPU, publishes the condition and calls WakeTask
// between W's check and its block, as a signal sender does. Rounds are counted up, never reset.
constexpr uint32_t SmpWakeRounds = 100;
constexpr uint64_t SmpWakeTimeoutTicks = 100;
// Ticks stop while a task holds the boot CPU with interrupts masked, so spins count iterations.
constexpr uint64_t SmpWakeSpinLimit = 100'000'000;

constinit Sync::SpinLock smp_wake_lock;
constinit Scheduler::WaitQueue smp_wake_queue;
std::atomic<uint32_t> smp_wake_started = 0;
std::atomic<uint32_t> smp_wake_checked = 0;
std::atomic<uint32_t> smp_wake_sent = 0;
std::atomic<uint32_t> smp_wake_done = 0;
std::atomic<uint32_t> smp_wake_target = 0;
std::atomic<bool> smp_wake_condition = false;
std::atomic<uint32_t> smp_wake_waiter_cpu = Cpu::MaximumCpus;
std::atomic<uint32_t> smp_wake_sender_cpu = Cpu::MaximumCpus;

void SmpWakeWaitFor(const std::atomic<uint32_t>& counter, uint32_t value)
{
    for (uint64_t spins = 0; counter.load(std::memory_order_acquire) < value; ++spins)
    {
        if (spins > SmpWakeSpinLimit)
        {
            Panic("SMP wake-up test: the partner task did not run");
        }
        Sync::CpuRelax();
    }
}

void SmpWakeCheckAfter(uint32_t round, uint64_t deadline)
{
    if (Time::TickCount() >= deadline || !smp_wake_condition.load(std::memory_order_acquire))
    {
        Panic("R3-04: a wake-up posted before the block was lost");
    }
    smp_wake_condition.store(false, std::memory_order_release);
    smp_wake_done.store(round, std::memory_order_release);
}

void SmpWakeBlockRound(uint32_t round)
{
    const uint64_t flags = smp_wake_lock.LockIrqSave();
    smp_wake_checked.store(round, std::memory_order_release);
    SmpWakeWaitFor(smp_wake_sent, round);
    const uint64_t deadline = Time::TickCount() + SmpWakeTimeoutTicks;
    Scheduler::WaitOn(smp_wake_queue, smp_wake_lock, deadline);
    smp_wake_lock.UnlockIrqRestore(flags);
    SmpWakeCheckAfter(round, deadline);
}

void SmpWakeSleepRound(uint32_t round)
{
    smp_wake_checked.store(round, std::memory_order_release);
    SmpWakeWaitFor(smp_wake_sent, round);
    const uint64_t deadline = Time::TickCount() + SmpWakeTimeoutTicks;
    Scheduler::SleepUntil(deadline);
    SmpWakeCheckAfter(round, deadline);
}

uint64_t SmpWakeWaiterTask(void*)
{
    smp_wake_waiter_cpu.store(Cpu::CurrentIndex(), std::memory_order_relaxed);
    smp_wake_target.store(Scheduler::CurrentTaskId(), std::memory_order_release);
    smp_wake_started.fetch_add(1U, std::memory_order_acq_rel);
    SmpWakeWaitFor(smp_wake_started, 2);
    for (uint32_t round = 1; round <= SmpWakeRounds; ++round)
    {
        SmpWakeBlockRound(round);
    }
    for (uint32_t round = SmpWakeRounds + 1; round <= 2 * SmpWakeRounds; ++round)
    {
        SmpWakeSleepRound(round);
    }
    return 0;
}

uint64_t SmpWakeSenderTask(void*)
{
    smp_wake_sender_cpu.store(Cpu::CurrentIndex(), std::memory_order_relaxed);
    smp_wake_started.fetch_add(1U, std::memory_order_acq_rel);
    SmpWakeWaitFor(smp_wake_started, 2);
    for (uint32_t round = 1; round <= 2 * SmpWakeRounds; ++round)
    {
        SmpWakeWaitFor(smp_wake_checked, round);
        smp_wake_condition.store(true, std::memory_order_release);
        Scheduler::WakeTask(smp_wake_target.load(std::memory_order_acquire));
        smp_wake_sent.store(round, std::memory_order_release);
        SmpWakeWaitFor(smp_wake_done, round);
    }
    return 0;
}

void RunSmpWakeTests()
{
    Scheduler::TaskId waiter;
    Scheduler::TaskId sender;
    if (!Scheduler::CreateTask(SmpWakeWaiterTask, nullptr, &waiter) ||
        !Scheduler::CreateTask(SmpWakeSenderTask, nullptr, &sender) ||
        !Scheduler::Wait(waiter, nullptr) || !Scheduler::Wait(sender, nullptr) ||
        !Scheduler::ReapTask(waiter) || !Scheduler::ReapTask(sender))
    {
        Panic("SMP wake-up test tasks did not finish");
    }
    if (smp_wake_waiter_cpu.load(std::memory_order_relaxed) ==
        smp_wake_sender_cpu.load(std::memory_order_relaxed))
    {
        Panic("SMP wake-up test: both tasks ran on one CPU");
    }
}

// More runnable tasks than CPUs, preempted anywhere in kernel mode, so tasks keep moving between
// CPUs. A task that is switched out between reading its CPU's index and its current-task slot
// would find another task there (R3-05).
constexpr uint32_t SmpMigrationTasks = 6;
constexpr uint64_t SmpMigrationTicks = 60;
constexpr uint32_t SmpMigrationBatch = 1000;

struct SmpMigrationSlot
{
    std::atomic<Scheduler::TaskId> id = 0;
    std::atomic<uint32_t> cpus_seen = 0;
    std::atomic<uint32_t> mismatches = 0;
};

SmpMigrationSlot smp_migration_slots[SmpMigrationTasks];

uint64_t SmpMigrationTask(void* argument)
{
    auto* slot = static_cast<SmpMigrationSlot*>(argument);
    Scheduler::TaskId self;
    while ((self = slot->id.load(std::memory_order_acquire)) == 0)
    {
        Sync::CpuRelax();
    }
    const uint64_t deadline = Time::TickCount() + SmpMigrationTicks;
    while (Time::TickCount() < deadline)
    {
        for (uint32_t iteration = 0; iteration < SmpMigrationBatch; ++iteration)
        {
            if (Scheduler::CurrentTaskId() != self)
            {
                slot->mismatches.fetch_add(1U, std::memory_order_relaxed);
            }
        }
        slot->cpus_seen.fetch_or(1U << Cpu::CurrentIndex(), std::memory_order_relaxed);
    }
    return 0;
}

void RunSmpCurrentTaskTests()
{
    Scheduler::TaskId task_ids[SmpMigrationTasks];
    Scheduler::EnablePreemption();
    bool created = true;
    for (uint32_t index = 0; index < SmpMigrationTasks && created; ++index)
    {
        created =
            Scheduler::CreateTask(SmpMigrationTask, &smp_migration_slots[index], &task_ids[index]);
        if (created)
        {
            smp_migration_slots[index].id.store(task_ids[index], std::memory_order_release);
        }
    }
    bool finished = created;
    for (uint32_t index = 0; index < SmpMigrationTasks && finished; ++index)
    {
        finished =
            Scheduler::Wait(task_ids[index], nullptr) && Scheduler::ReapTask(task_ids[index]);
    }
    Scheduler::DisablePreemption();
    if (!finished)
    {
        Panic("SMP current-task test tasks did not finish");
    }
    uint32_t mismatches = 0;
    bool migrated = false;
    for (const SmpMigrationSlot& slot : smp_migration_slots)
    {
        mismatches += slot.mismatches.load(std::memory_order_relaxed);
        const uint32_t seen = slot.cpus_seen.load(std::memory_order_relaxed);
        migrated = migrated || (seen & (seen - 1)) != 0;
    }
    if (mismatches != 0)
    {
        Panic("R3-05: a task read another CPU's current task");
    }
    if (!migrated)
    {
        Panic("SMP current-task test: no task moved between CPUs");
    }
}

} // namespace

void CheckPageAttributeTables()
{
    const uint64_t boot_table = Arch::CpuFeatures::PageAttributeTableOf(0);
    if (Arch::CpuFeatures::WriteCombiningAvailable() && ((boot_table >> 8) & 0xFF) != 0x01)
    {
        Panic("PAT entry 1 is not write-combining");
    }
    for (uint32_t cpu = 1; cpu < Smp::OnlineCpuCount(); ++cpu)
    {
        if (Arch::CpuFeatures::PageAttributeTableOf(cpu) != boot_table)
        {
            Panic("A CPU's page-attribute table differs from CPU 0's");
        }
    }
}

void RunSmpTests()
{
    uint64_t busy_before[Cpu::MaximumCpus];
    for (uint32_t cpu = 0; cpu < Cpu::MaximumCpus; ++cpu)
    {
        busy_before[cpu] = Scheduler::BusyTickCount(cpu);
    }
    Scheduler::TaskId task_ids[SmpTestTasks];
    for (Scheduler::TaskId& task_id : task_ids)
    {
        if (!Scheduler::CreateTask(SmpTask, nullptr, &task_id))
        {
            Panic("Could not create SMP test task");
        }
    }
    for (const Scheduler::TaskId task_id : task_ids)
    {
        if (!Scheduler::Wait(task_id, nullptr) || !Scheduler::ReapTask(task_id))
        {
            Panic("SMP test task did not finish");
        }
    }
    uint32_t cpus_used = 0;
    uint32_t cpus_counted_busy = 0;
    for (uint32_t cpu = 0; cpu < Cpu::MaximumCpus; ++cpu)
    {
        if ((smp_cpus_seen.load(std::memory_order_relaxed) & (1U << cpu)) != 0)
        {
            ++cpus_used;
            cpus_counted_busy += Scheduler::BusyTickCount(cpu) > busy_before[cpu] ? 1 : 0;
        }
    }
    uint64_t counted;
    {
        Sync::SpinLockGuard guard(smp_counter_lock);
        counted = smp_counter;
    }
    if (smp_concurrent_tasks.load(std::memory_order_relaxed) != SmpTestTasks ||
        cpus_used != SmpTestTasks || counted != SmpTestTasks * SmpCounterIterations)
    {
        Panic("Tasks did not run concurrently on separate CPUs");
    }
    if (cpus_counted_busy != SmpTestTasks)
    {
        Panic("Busy CPUs were not counted");
    }
    RunSmpWakeTests();
    RunSmpCurrentTaskTests();
    CheckPageAttributeTables();
    Serial::Write("KERN/SMP: tasks ran concurrently on 3 CPUs; locked counter exact; busy CPUs "
                  "counted; wake-ups across CPUs kept; current task stable across migration; "
                  "page-attribute table equal on every CPU\n");
}

namespace
{

// The last sector before the root's partition, which nothing else uses.
constexpr uint64_t ScratchSector = 2047;
constexpr char BootCountMagic[] = "FOSBOOT";

uint8_t PatternByte(uint32_t index, uint64_t boot_count)
{
    return static_cast<uint8_t>(static_cast<uint64_t>(index) * 7 + boot_count);
}

// The disk's FAT16 partition, its second, which nothing mounts at boot. The host-side check in
// tools/smoke/cases/storage.py rebuilds the same text.
constexpr char FatPoint[] = "/fat";
constexpr char PersistentFile[] = "/fat/PERSIST.TXT";
constexpr char ScratchFile[] = "/fat/SCRATCH.TMP";
constexpr uint32_t PersistentLines = 200;

uint64_t FormatLine(char (&line)[48], uint64_t boot_count, uint32_t line_number)
{
    if (!String::FormatTo(line, sizeof(line), "FeatherOS boot {} line {}\n", boot_count,
                          line_number))
    {
        Panic("Storage test line formatting failed");
    }
    uint64_t length = 0;
    while (line[length] != '\0')
    {
        ++length;
    }
    return length;
}

void WriteLines(VFS::FileHandle* file, uint64_t boot_count, uint32_t line_count)
{
    for (uint32_t line_number = 0; line_number < line_count; ++line_number)
    {
        char line[48];
        const uint64_t length = FormatLine(line, boot_count, line_number);
        uint64_t written;
        if (!VFS::Write(file, line, length, &written) || written != length)
        {
            Panic("Storage test file write failed");
        }
    }
}

void CheckPersistentFile(uint64_t boot_count)
{
    VFS::FileHandle file;
    if (!VFS::Open(PersistentFile, &file))
    {
        Panic("Storage test file is missing");
    }
    for (uint32_t line_number = 0; line_number < PersistentLines; ++line_number)
    {
        char expected[48];
        const uint64_t length = FormatLine(expected, boot_count, line_number);
        char actual[48];
        uint64_t bytes_read;
        if (!VFS::Read(&file, actual, length, &bytes_read) || bytes_read != length)
        {
            Panic("Storage test file is too short");
        }
        for (uint64_t index = 0; index < length; ++index)
        {
            if (actual[index] != expected[index])
            {
                Panic("Storage test file has the wrong contents");
            }
        }
    }
    char extra;
    uint64_t bytes_read;
    if (!VFS::Read(&file, &extra, 1, &bytes_read) || bytes_read != 0)
    {
        Panic("Storage test file is too long");
    }
    VFS::Close(&file);
}

// 0 when the disk cannot say.
uint64_t FreeDiskBlocks()
{
    FeatherDisk::VolumeStatistics statistics = {};
    Filesystem::CoreDriver* const volume = Filesystem::Drivers::VolumeOf(VFS::MountedAt(FatPoint));
    return volume != nullptr && volume->Statistics(&statistics) ? statistics.free_blocks : 0;
}

// Rewrites the previous boot's file in place, then checks that deleting a file returns its
// clusters.
void RunFileTests(uint64_t boot_count)
{
    VFS::FileHandle file;
    const bool exists = VFS::Open(PersistentFile, &file);
    if (exists != (boot_count > 1))
    {
        Panic("Storage test file state does not match the boot count");
    }
    if (exists)
    {
        VFS::Close(&file);
        CheckPersistentFile(boot_count - 1);
        if (!VFS::Open(PersistentFile, &file) || !VFS::Truncate(&file, 0))
        {
            Panic("Storage test file truncation failed");
        }
    }
    else if (!VFS::Create(PersistentFile, &file))
    {
        Panic("Storage test file creation failed");
    }
    WriteLines(&file, boot_count, PersistentLines);
    VFS::Close(&file);
    CheckPersistentFile(boot_count);

    const uint64_t free_clusters = FreeDiskBlocks();
    if (!VFS::Create(ScratchFile, &file))
    {
        Panic("Storage scratch file creation failed");
    }
    WriteLines(&file, boot_count, 100);
    VFS::Close(&file);
    if (FreeDiskBlocks() >= free_clusters || !VFS::Remove(ScratchFile) ||
        FreeDiskBlocks() != free_clusters)
    {
        Panic("Removing the storage scratch file did not free its clusters");
    }
}

void MountFat16()
{
    if (VFS::Mount("fat16", "vda1", FatPoint) != VFS::MountResult::NotFound ||
        VFS::Mount("ext2", "vda2", FatPoint) != VFS::MountResult::NotFound ||
        VFS::Mount("fat16", "vda2", FatPoint) != VFS::MountResult::Done)
    {
        Panic("Mounting the FAT16 partition failed");
    }
}

// For the files tools/create_test_disk.py puts on the disk.
bool ReadsAs(const char* path, const char* expected)
{
    VFS::FileHandle file;
    if (!VFS::Open(path, &file))
    {
        return false;
    }
    char contents[64];
    uint64_t length = 0;
    const bool read = VFS::Read(&file, contents, sizeof(contents), &length);
    VFS::Close(&file);
    uint64_t index = 0;
    while (read && index < length && expected[index] == contents[index])
    {
        ++index;
    }
    return read && index == length && expected[index] == '\0';
}

// Lines of "extN line NNNNN\n", past what direct blocks reach: the ext2 and ext3 partitions'
// big.txt.
bool BigFileMatches(const char* path, const char (&prefix)[11], uint32_t lines)
{
    constexpr uint64_t LineLength = 16;
    VFS::FileHandle file{};
    if (!VFS::Open(path, &file) || file.size != lines * LineLength)
    {
        VFS::Close(&file);
        return false;
    }
    bool matches = true;
    for (uint32_t line = 0; matches && line < lines; ++line)
    {
        char text[LineLength];
        uint64_t length = 0;
        matches = VFS::Read(&file, text, LineLength, &length) && length == LineLength;
        for (uint32_t index = 0; matches && index < sizeof(prefix) - 1; ++index)
        {
            matches = text[index] == prefix[index];
        }
        uint32_t number = line;
        for (uint32_t digit = 0; matches && digit < 5; ++digit)
        {
            matches = text[14 - digit] == static_cast<char>('0' + number % 10);
            number /= 10;
        }
        matches = matches && text[15] == '\n';
    }
    VFS::Close(&file);
    return matches;
}

// The file the read-write checks write: 1000 lines of "feather ext2 line NNNNN\n", past the
// 12 direct blocks of the test disk's 1 KiB blocks. tools/smoke/cases/storage.py checks it too.
constexpr uint32_t Ext2DataLines = 1000;
constexpr uint64_t Ext2DataLineLength = 24;
constexpr uint64_t Ext2DataSize = Ext2DataLines * Ext2DataLineLength;

struct Ext2Data
{
    char bytes[Ext2DataSize];
    char read_back[Ext2DataSize];
};

void FillExt2Data(char* bytes)
{
    constexpr char Prefix[] = "feather ext2 line ";
    for (uint32_t line = 0; line < Ext2DataLines; ++line)
    {
        char* text = bytes + line * Ext2DataLineLength;
        for (uint32_t index = 0; index < sizeof(Prefix) - 1; ++index)
        {
            text[index] = Prefix[index];
        }
        uint32_t number = line;
        for (uint32_t digit = 0; digit < 5; ++digit)
        {
            text[22 - digit] = static_cast<char>('0' + number % 10);
            number /= 10;
        }
        text[23] = '\n';
    }
}

bool WriteNew(const char* path, const char* data, uint64_t length)
{
    VFS::FileHandle file{};
    if (!VFS::Create(path, &file))
    {
        return false;
    }
    uint64_t written = 0;
    const bool done = VFS::Write(&file, data, length, &written) && written == length;
    VFS::Close(&file);
    return done;
}

bool HoldsExt2Data(const char* path, Ext2Data* data)
{
    VFS::FileHandle file{};
    if (!VFS::Open(path, &file))
    {
        return false;
    }
    uint64_t length = 0;
    const bool read = file.size == Ext2DataSize &&
                      VFS::Read(&file, data->read_back, Ext2DataSize, &length) &&
                      length == Ext2DataSize;
    VFS::Close(&file);
    for (uint64_t index = 0; read && index < Ext2DataSize; ++index)
    {
        if (data->read_back[index] != data->bytes[index])
        {
            return false;
        }
    }
    return read;
}

bool LinkCountIs(const char* path, uint32_t count)
{
    VFS::FileInfo info{};
    return VFS::Stat(path, &info) && info.link_count == count;
}

bool LinkTargetIs(const char* path, const char* expected)
{
    char target[32];
    uint32_t length = 0;
    if (!VFS::ReadLink(path, target, sizeof(target), &length) || length >= sizeof(target))
    {
        return false;
    }
    target[length] = '\0';
    uint32_t index = 0;
    while (expected[index] != '\0' && expected[index] == target[index])
    {
        ++index;
    }
    return expected[index] == '\0' && index == length;
}

struct VolumePath
{
    char text[64];
};

// root is "" for the root filesystem or the mount point of another volume.
VolumePath Join(const char* root, const char* tail)
{
    VolumePath path{};
    if (!String::FormatTo(path.text, sizeof(path.text), "{}{}", root, tail))
    {
        Panic("A storage test path is too long");
    }
    return path;
}

// The first boot builds /os on a volume; the second checks it and changes it again. After each
// boot the harness runs e2fsck -fn on the partitions and reads them with debugfs.
void WriteVolumeFirstBoot(const char* root, Ext2Data* data)
{
    constexpr char Short[] = "short\nand the rest is truncated away";
    VFS::FileHandle file{};
    if (!VFS::MakeDirectory(Join(root, "/os").text) ||
        !WriteNew(Join(root, "/os/data.txt").text, data->bytes, Ext2DataSize) ||
        !VFS::Link(Join(root, "/os/data.txt").text, Join(root, "/os/data-link.txt").text) ||
        !VFS::SymbolicLink(Join(root, "/os/to-data").text, "data.txt") ||
        !VFS::MakeDirectory(Join(root, "/os/sub").text) ||
        !WriteNew(Join(root, "/os/scratch.txt").text, "moved\n", 6) ||
        !VFS::Rename(Join(root, "/os/scratch.txt").text, Join(root, "/os/sub/moved.txt").text) ||
        !WriteNew(Join(root, "/os/short.txt").text, Short, sizeof(Short) - 1) ||
        !WriteNew(Join(root, "/os/gone.txt").text, "gone\n", 5) ||
        !VFS::Remove(Join(root, "/os/gone.txt").text) ||
        !VFS::MakeDirectory(Join(root, "/os/empty").text) ||
        !VFS::RemoveDirectory(Join(root, "/os/empty").text))
    {
        Panic("Writing a volume failed");
    }
    if (!VFS::Open(Join(root, "/os/short.txt").text, &file) || !VFS::Truncate(&file, 6))
    {
        Panic("Truncating a file failed");
    }
    VFS::Close(&file);
    if (VFS::MakeDirectory(Join(root, "/os").text) ||
        VFS::LastError() != User::SyscallErrorExists ||
        VFS::RemoveDirectory(Join(root, "/os/sub").text) ||
        VFS::LastError() != User::SyscallErrorNotEmpty ||
        VFS::Link(Join(root, "/os/sub").text, Join(root, "/os/sub-link").text) ||
        VFS::LastError() != User::SyscallErrorNotPermitted ||
        VFS::Rename(Join(root, "/os").text, Join(root, "/os/sub/inside").text) ||
        VFS::LastError() != User::SyscallErrorInvalidArgument ||
        VFS::Create(Join(root, "/missing/new.txt").text, &file) ||
        VFS::LastError() != User::SyscallErrorNotFound)
    {
        Panic("A change failed with the wrong error");
    }
}

void ChangeVolumeSecondBoot(const char* root, Ext2Data* data)
{
    VFS::FileInfo info{};
    if (!HoldsExt2Data(Join(root, "/os/data.txt").text, data) ||
        !HoldsExt2Data(Join(root, "/os/data-link.txt").text, data) ||
        !LinkCountIs(Join(root, "/os/data.txt").text, 2) ||
        !LinkTargetIs(Join(root, "/os/to-data").text, "data.txt") ||
        !ReadsAs(Join(root, "/os/sub/moved.txt").text, "moved\n") ||
        !ReadsAs(Join(root, "/os/short.txt").text, "short\n") ||
        VFS::IsDirectory(Join(root, "/os/empty").text) ||
        VFS::Stat(Join(root, "/os/gone.txt").text, &info))
    {
        Panic("A volume lost what the first boot wrote");
    }
    VFS::FileHandle file{};
    uint64_t written = 0;
    if (!VFS::Remove(Join(root, "/os/data.txt").text) ||
        !LinkCountIs(Join(root, "/os/data-link.txt").text, 1) ||
        !VFS::Remove(Join(root, "/os/to-data").text) ||
        !VFS::Rename(Join(root, "/os/sub").text, Join(root, "/moved-sub").text) ||
        !VFS::Open(Join(root, "/os/short.txt").text, &file) || !VFS::Seek(&file, file.size) ||
        !VFS::Write(&file, "more\n", 5, &written))
    {
        Panic("Changing a volume again failed");
    }
    VFS::Close(&file);
    if (!HoldsExt2Data(Join(root, "/os/data-link.txt").text, data) ||
        !ReadsAs(Join(root, "/moved-sub/moved.txt").text, "moved\n") ||
        !ReadsAs(Join(root, "/os/short.txt").text, "short\nmore\n"))
    {
        Panic("A volume read back different contents after the second changes");
    }
}

uint64_t TextLength(const char* text)
{
    uint64_t length = 0;
    while (text[length] != '\0')
    {
        ++length;
    }
    return length;
}

bool SameText(const char* left, const char* right)
{
    while (*left != '\0' && *left == *right)
    {
        ++left;
        ++right;
    }
    return *left == *right;
}

// The directory has count entries, name among them with the type bits given.
bool ListsWith(const char* path, uint32_t count, const char* name, uint32_t type)
{
    const Memory::HeapObject<Filesystem::DirectoryEntry> entry;
    bool found = false;
    uint32_t index = 0;
    for (; entry && VFS::ReadDirectory(path, index, &*entry); ++index)
    {
        found = found || (SameText(entry->name, name) && entry->type == type);
    }
    return found && index == count;
}

bool MountedAs(const char* point, const char* type, const char* source, bool read_only)
{
    const Memory::HeapObject<Procfs::MountStatus> status;
    for (uint32_t index = 0; status && VFS::DescribeMount(index, &*status); ++index)
    {
        if (SameText(status->point, point))
        {
            return SameText(status->type, type) && SameText(status->source, source) &&
                   status->read_only == read_only;
        }
    }
    return false;
}

// The ext4 partition's extents.bin (tools/create_test_disk.py): 2048 blocks of 1 KiB, each 32
// lines of "ext4 block BBBB line LL extents\n", except every fourth block, a hole of zeros. With
// 512 extents its tree is two levels deep.
constexpr uint32_t ExtentFileBlocks = 2048;
constexpr uint32_t ExtentBlockSize = 1024;
constexpr uint32_t ExtentLineLength = 32;

struct ExtentBlock
{
    char bytes[ExtentBlockSize];
};

void WriteDigits(char* text, uint32_t value, uint32_t count)
{
    for (uint32_t digit = count; digit-- > 0;)
    {
        text[digit] = static_cast<char>('0' + value % 10);
        value /= 10;
    }
}

bool ExtentBlockMatches(const char* bytes, uint32_t block)
{
    if (block % 4 == 3)
    {
        for (uint32_t index = 0; index < ExtentBlockSize; ++index)
        {
            if (bytes[index] != '\0')
            {
                return false;
            }
        }
        return true;
    }
    char expected[] = "ext4 block 0000 line 00 extents\n";
    static_assert(sizeof(expected) == ExtentLineLength + 1);
    WriteDigits(expected + 11, block, 4);
    for (uint32_t line = 0; line < ExtentBlockSize / ExtentLineLength; ++line)
    {
        WriteDigits(expected + 21, line, 2);
        for (uint32_t index = 0; index < ExtentLineLength; ++index)
        {
            if (bytes[line * ExtentLineLength + index] != expected[index])
            {
                return false;
            }
        }
    }
    return true;
}

bool ExtentFileMatches(const char* path)
{
    const Memory::HeapObject<ExtentBlock> block;
    VFS::FileHandle file{};
    if (!block || !VFS::Open(path, &file))
    {
        return false;
    }
    bool matches = file.size == uint64_t{ExtentFileBlocks} * ExtentBlockSize;
    for (uint32_t number = 0; matches && number < ExtentFileBlocks; ++number)
    {
        uint64_t length = 0;
        matches = VFS::Read(&file, block->bytes, ExtentBlockSize, &length) &&
                  length == ExtentBlockSize && ExtentBlockMatches(block->bytes, number);
    }
    VFS::Close(&file);
    return matches;
}

// Nothing may change a read-only volume.
bool RefusesChanges(const char* point)
{
    char path[32];
    VFS::FileHandle file{};
    return String::FormatTo(path, sizeof(path), "{}/hello.txt", point) && VFS::IsReadOnly(path) &&
           !VFS::Remove(path) && VFS::LastError() == User::SyscallErrorReadOnly &&
           String::FormatTo(path, sizeof(path), "{}/new.txt", point) && !VFS::Create(path, &file) &&
           VFS::LastError() == User::SyscallErrorReadOnly &&
           String::FormatTo(path, sizeof(path), "{}/new", point) && !VFS::MakeDirectory(path);
}

// A read-only mount never replays a journal: what the first boot's writeback committed to the log
// is not visible yet, and what the first boot wrote and unmounted is.
void CheckReadOnlyBeforeReplay(const char* type, const char* source, const char* point)
{
    VFS::FileInfo info{};
    if (VFS::Mount(type, source, point, Filesystem::MountMode::ReadOnly) !=
            VFS::MountResult::Done ||
        !MountedAs(point, type, source, true) || !RefusesChanges(point) ||
        VFS::Stat(Join(point, "/periodic.txt").text, &info) ||
        !VFS::Stat(Join(point, "/os/data.txt").text, &info) ||
        VFS::Unmount(point) != VFS::MountResult::Done)
    {
        Panic("A read-only ext3 mount replayed its journal or took a change");
    }
}

// The first boot's shell session wrote /periodic.txt and stopped without unmounting, so the next
// writable mount replays the journal and finds it.
void CheckReplayedFile(const char* root, const char* text)
{
    if (!ReadsAs(Join(root, "/periodic.txt").text, text) ||
        !VFS::Rename(Join(root, "/periodic.txt").text, Join(root, "/os/replayed.txt").text))
    {
        Panic("An ext3 or ext4 mount did not replay the writeback's change");
    }
}

// The ext4 root's /samples (tools/create_test_disk.py): the ext4 test files, the depth-2 extent
// file among them.
bool SamplesMatch()
{
    return ReadsAs("/samples/hello.txt", "Hello from the ext4 partition.\n") &&
           ReadsAs("/samples/docs/nested/deep.txt", "nested ext4 file\n") &&
           ExtentFileMatches("/samples/extents.bin") &&
           LinkTargetIs("/samples/link", "docs/nested/deep.txt") &&
           ListsWith("/samples/docs", 1, "nested", User::ModeDirectory);
}

// The test disk's root holds BLOCK.TXT; the kernel itself reads no file from the root.
void CheckRootFile()
{
    constexpr char Contents[] = "FeatherOS root volume OK";
    VFS::FileInfo info{};
    if (!VFS::Stat("/BLOCK.TXT", &info) || info.size != sizeof(Contents) - 1 ||
        !ReadsAs("/BLOCK.TXT", Contents))
    {
        Panic("The root's /BLOCK.TXT read back different contents");
    }
}

// The root's journal gets the changes and is not closed here: the first boot's shell session stops
// the machine, so the second boot's root mount replays what only the writeback task committed.
void CheckRoot(uint64_t boot_count, Ext2Data* data)
{
    if (!SamplesMatch())
    {
        Panic("The ext4 root read back different contents");
    }
    if (boot_count == 1)
    {
        WriteVolumeFirstBoot("", data);
    }
    else if (boot_count == 2)
    {
        CheckReplayedFile("", "periodic ext4\n");
        ChangeVolumeSecondBoot("", data);
    }
    if (!VFS::SyncAll())
    {
        Panic("Syncing the written ext4 root failed");
    }
}

// The initramfs's default of /etc/<name> followed by suffix.
bool EtcFileIs(const char* name, const char* suffix)
{
    char path[sizeof("/etc/") + Initramfs::NameCapacity];
    if (!String::FormatTo(path, sizeof(path), "/etc/{}", name))
    {
        return false;
    }
    uint64_t suffix_length = 0;
    while (suffix[suffix_length] != '\0')
    {
        ++suffix_length;
    }
    Initramfs::File archive;
    VFS::FileHandle file{};
    if (!Initramfs::Open("etc", name, &archive) || !VFS::Open(path, &file))
    {
        return false;
    }
    bool same = file.size == archive.size + suffix_length;
    char chunk[64];
    uint64_t offset = 0;
    uint64_t count = 0;
    while (same && VFS::Read(&file, chunk, sizeof(chunk), &count) && count != 0)
    {
        for (uint64_t index = 0; index < count; ++index, ++offset)
        {
            const uint64_t past = offset < archive.size ? 0 : offset - archive.size;
            if (past >= suffix_length && offset >= archive.size)
            {
                same = false;
                break;
            }
            const char expected =
                offset < archive.size ? static_cast<char>(archive.data[offset]) : suffix[past];
            same = same && chunk[index] == expected;
        }
    }
    VFS::Close(&file);
    return same && offset == archive.size + suffix_length;
}

bool AppendTo(const char* path, const char* text)
{
    VFS::FileHandle file{};
    uint64_t length = 0;
    while (text[length] != '\0')
    {
        ++length;
    }
    uint64_t written = 0;
    const bool done = VFS::Open(path, &file) && VFS::Seek(&file, file.size) &&
                      VFS::Write(&file, text, length, &written) && written == length;
    VFS::Close(&file);
    return done;
}

bool CreateWith(const char* path, const char* text)
{
    VFS::FileHandle file{};
    uint64_t length = 0;
    while (text[length] != '\0')
    {
        ++length;
    }
    uint64_t written = 0;
    const bool done =
        VFS::Create(path, &file) && VFS::Write(&file, text, length, &written) && written == length;
    VFS::Close(&file);
    return done;
}

bool FileHolds(const char* path, const char* text)
{
    VFS::FileHandle file{};
    if (!VFS::Open(path, &file))
    {
        return false;
    }
    char chunk[64];
    uint64_t offset = 0;
    uint64_t count = 0;
    bool same = true;
    while (same && VFS::Read(&file, chunk, sizeof(chunk), &count) && count != 0)
    {
        for (uint64_t index = 0; same && index < count; ++index, ++offset)
        {
            same = text[offset] != '\0' && chunk[index] == text[offset];
        }
    }
    VFS::Close(&file);
    return same && text[offset] == '\0';
}

// The init service files the harness expects (tools/smoke/cases/storage.py): init reads them at
// the end of each boot, so the marker is printed twice and dhcp is not started either time.
constexpr char ServiceFile[] = "# storage-service-marker\n"
                               "once grep storage-service-marker /etc/init.d/storage\n";
constexpr char DisabledFile[] = "# storage test\nhttpd\nntp\ndhcp\n";

// /etc is the root's own directory, not the RAM copy; hosts and resolv.conf keep an edit of the
// first boot, the administrator's service and disabled files persist, and a default deleted on the
// second boot comes back at the next UseRootEtc.
void CheckEtc(uint64_t boot_count)
{
    constexpr char FirstEdit[] = "# storage test boot 1\n";
    constexpr char SecondEdit[] = "# storage test boot 2\n";
    if (VFS::IsMountPoint("/etc") || !VFS::IsDirectory("/etc") || VFS::IsReadOnly("/etc/hosts"))
    {
        Panic("/etc is not the writable root's directory");
    }
    if (boot_count == 1)
    {
        if (!EtcFileIs("hosts", "") || !EtcFileIs("resolv.conf", "") ||
            !AppendTo("/etc/hosts", FirstEdit) || !AppendTo("/etc/resolv.conf", FirstEdit))
        {
            Panic("The root's /etc does not hold the defaults or took no edit");
        }
        VFS::FileInfo info;
        if (VFS::Stat("/etc/init.conf", &info) || VFS::Stat("/etc/init.d", &info) ||
            !VFS::Stat("/etc/init.disabled", &info) || !VFS::Remove("/etc/init.disabled") ||
            !VFS::MakeDirectory("/etc/init.d") || !CreateWith("/etc/init.d/storage", ServiceFile) ||
            !CreateWith("/etc/init.disabled", DisabledFile))
        {
            Panic("The root's /etc has init files by default or took no service");
        }
    }
    else if (boot_count == 2)
    {
        if (!EtcFileIs("hosts", FirstEdit) || !EtcFileIs("resolv.conf", FirstEdit) ||
            !FileHolds("/etc/init.d/storage", ServiceFile) ||
            !FileHolds("/etc/init.disabled", DisabledFile))
        {
            Panic("The root's /etc lost the first boot's edits or init files");
        }
        VFS::FileInfo info;
        if (!VFS::Remove("/etc/resolv.conf") || VFS::Stat("/etc/resolv.conf", &info) ||
            !VFS::UseRootEtc() || !EtcFileIs("resolv.conf", "") || !EtcFileIs("hosts", FirstEdit) ||
            !AppendTo("/etc/hosts", SecondEdit))
        {
            Panic("A deleted /etc default did not come back or an edit was overwritten");
        }
    }
}

void CheckRootReadOnly(const char* kept, Ext2Data* data)
{
    if (VFS::Mount("ext4", "vda2", "/", Filesystem::MountMode::ReadOnly) !=
            VFS::MountResult::NotFound ||
        VFS::Mount("ext2", "vda1", "/", Filesystem::MountMode::ReadOnly) !=
            VFS::MountResult::NotFound ||
        VFS::Mount("ext4", "vda1", "/", Filesystem::MountMode::ReadOnly) != VFS::MountResult::Done)
    {
        Panic("Mounting the root read-only failed");
    }
    if (!MountedAs("/", "ext4", "vda1", true) || !SamplesMatch() ||
        (kept != nullptr && !HoldsExt2Data(kept, data)))
    {
        Panic("The ext4 root read back different contents");
    }
    VFS::FileHandle file{};
    if (!RefusesChanges("/samples") || VFS::Open("/samples/link", &file))
    {
        Panic("The read-only ext4 root took a change or opened a link");
    }
    if (VFS::Unmount("/") != VFS::MountResult::Done || VFS::IsDirectory("/samples/docs"))
    {
        Panic("Unmounting the read-only root failed");
    }
}

// Nothing runs yet, so once the other mounts are out of the way the root can be unmounted, mounted
// read-only and read-write again, and the FAT16 file written before must still be there. The
// root's changes of this boot are there too: unmounting the ext4 root closed its journal.
void CheckRemount(uint64_t boot_count, Ext2Data* data)
{
    constexpr const char* InnerPoints[] = {"/system", "/etc", "/dev", "/proc", "/tmp", FatPoint};
    constexpr char RootFile[] = "/BLOCK.TXT";
    if (VFS::Unmount("/") != VFS::MountResult::Busy)
    {
        Panic("Unmounting / with mounts inside it did not fail busy");
    }
    for (const char* point : InnerPoints)
    {
        if (VFS::IsMountPoint(point) && VFS::Unmount(point) != VFS::MountResult::Done)
        {
            Panic("Storage test could not unmount a filesystem inside /");
        }
    }
    VFS::FileHandle file;
    if (!VFS::Open(RootFile, &file) || VFS::Unmount("/") != VFS::MountResult::Busy)
    {
        Panic("Unmounting / with an open file did not fail busy");
    }
    VFS::Close(&file);
    if (VFS::Unmount("/") != VFS::MountResult::Done || VFS::Open(RootFile, &file))
    {
        Panic("Unmounting the root failed");
    }
    const char* kept = nullptr;
    if (boot_count == 1 || boot_count == 2)
    {
        kept = boot_count == 1 ? "/os/data.txt" : "/os/data-link.txt";
    }
    CheckRootReadOnly(kept, data);
    if (VFS::Mount("ext4", "vda1", "/") != VFS::MountResult::Done || VFS::IsReadOnly(RootFile))
    {
        Panic("Mounting the root read-write again failed");
    }
    if (!VFS::MountBuiltIn() || VFS::Mount("fat16", "vda2", FatPoint) != VFS::MountResult::Done ||
        !VFS::UseRootEtc())
    {
        Panic("Storage test could not mount the filesystems inside / again");
    }
    CheckPersistentFile(boot_count);
}

bool RefusesCreate(const char* point)
{
    char path[32];
    VFS::FileHandle file{};
    return String::FormatTo(path, sizeof(path), "{}/remount-new.txt", point) &&
           !VFS::Create(path, &file) && VFS::LastError() == User::SyscallErrorReadOnly;
}

// The partition's superblock, 1024 bytes in, names needs_recovery (incompatible feature 0x4).
bool PartitionNeedsRecovery(size_t number)
{
    FeatherDisk::Partition::Range ranges[16] = {};
    const size_t count = FeatherDisk::Partition::Find(BlockDevice::CoreDevice(), ranges);
    uint8_t sector[BlockDevice::SectorSize];
    size_t index = 0;
    while (index < count && ranges[index].number != number)
    {
        ++index;
    }
    if (index == count || !BlockDevice::ReadSector(ranges[index].first_sector + 2, sector))
    {
        Panic("Could not read the root's superblock");
    }
    constexpr uint32_t IncompatOffset = 0x60;
    constexpr uint8_t NeedsRecoveryBit = 0x4;
    return (sector[IncompatOffset] & NeedsRecoveryBit) != 0;
}

bool RemountTo(const char* point, Filesystem::MountMode mode, bool read_only, const char* type,
               const char* source)
{
    return VFS::Remount(point, mode) == VFS::MountResult::Done &&
           MountedAs(point, type, source, read_only);
}

// At the end of the storage test's mounts: the root and /fat change mode in place, the root's
// journal is closed on the way to read-only, and only the root's own /etc follows it.
void CheckRootRemount(uint64_t boot_count)
{
    constexpr char RemountFile[] = "/os/remount.txt";
    constexpr char Text[] = "remounted\n";
    VFS::FileHandle file{};
    VFS::Remove(RemountFile);
    if (!RemountTo("/", Filesystem::MountMode::ReadOnly, true, "ext4", "vda1") ||
        PartitionNeedsRecovery(1))
    {
        Panic("The root's read-only remount left its journal needing recovery");
    }
    if (!RefusesChanges("/samples") || !RefusesCreate("/etc") || !RefusesCreate("/") ||
        VFS::IsMountPoint("/etc"))
    {
        Panic("The read-only root or its /etc took a change");
    }
    const bool tmp_created = VFS::Create("/tmp/remount.txt", &file);
    VFS::Close(&file);
    if (!tmp_created || !VFS::Remove("/tmp/remount.txt"))
    {
        Panic("/tmp refused a change while the root was read-only");
    }
    if (!RemountTo("/", Filesystem::MountMode::ReadWrite, false, "ext4", "vda1") ||
        !WriteNew(RemountFile, Text, sizeof(Text) - 1))
    {
        Panic("The root did not remount read-write");
    }
    if (!RemountTo("/", Filesystem::MountMode::ReadOnly, true, "ext4", "vda1") ||
        PartitionNeedsRecovery(1) || !ReadsAs(RemountFile, Text) || !SamplesMatch() ||
        VFS::Create(RemountFile, &file))
    {
        Panic("The root read back wrong after a read-only remount");
    }
    if (!RemountTo("/", Filesystem::MountMode::ReadWrite, false, "ext4", "vda1") ||
        !VFS::Remove(RemountFile) || VFS::IsReadOnly("/etc/hosts"))
    {
        Panic("The root did not remount read-write again");
    }
    if (!RemountTo(FatPoint, Filesystem::MountMode::ReadOnly, true, "fat16", "vda2") ||
        !RefusesCreate(FatPoint) ||
        !RemountTo(FatPoint, Filesystem::MountMode::ReadWrite, false, "fat16", "vda2") ||
        !RemountTo(FatPoint, Filesystem::MountMode::ReadWrite, false, "fat16", "vda2"))
    {
        Panic("The FAT16 partition did not remount");
    }
    CheckPersistentFile(boot_count);
}

// The ext2 partition's files, which tools/create_test_disk.py makes.
bool Ext2FilesMatch()
{
    return ReadsAs("/ext2/hello.txt", "Hello from the ext2 partition.\n") &&
           ReadsAs("/ext2/docs/notes/deep.txt", "nested ext2 file\n") &&
           BigFileMatches("/ext2/big.txt", "ext2 line ", 5000) &&
           LinkTargetIs("/ext2/fast-link", "hello.txt");
}

void CheckExt2ReadOnly()
{
    VFS::FileHandle file{};
    if (VFS::Mount("ext2", "vda6", "/ext2", Filesystem::MountMode::ReadOnly) !=
            VFS::MountResult::Done ||
        !MountedAs("/ext2", "ext2", "vda6", true) || !Ext2FilesMatch() ||
        !RefusesChanges("/ext2") || VFS::Open("/ext2/fast-link", &file) ||
        VFS::Unmount("/ext2") != VFS::MountResult::Done || VFS::IsDirectory("/ext2/docs"))
    {
        Panic("A read-only ext2 mount took a change or opened a link");
    }
}

// The disk's third and sixth partitions, ext3 and ext2, mounted read-write; the first boot writes
// both and unmounts, the second finds the first boot's shell session's changes (ext2 synced by the
// writeback task, ext3 by replaying its journal). The originals are never changed.
void CheckExt3AndExt2(uint64_t boot_count, Ext2Data* data)
{
    if (VFS::Mount("ext2", "vda3", "/ext3") != VFS::MountResult::NotFound ||
        VFS::Mount("ext4", "vda3", "/ext3") != VFS::MountResult::NotFound ||
        VFS::Mount("ext3", "vda6", "/ext2") != VFS::MountResult::NotFound ||
        VFS::Mount("ext4", "vda6", "/ext2") != VFS::MountResult::NotFound ||
        VFS::Mount("ext2", "vda1", "/ext2") != VFS::MountResult::NotFound ||
        VFS::Mount("ext3", "vda1", "/ext2") != VFS::MountResult::NotFound)
    {
        Panic("Mounting an ext2, ext3 or ext4 partition by the wrong type did not fail");
    }
    if (boot_count == 2)
    {
        CheckReadOnlyBeforeReplay("ext3", "vda3", "/ext3");
    }
    CheckExt2ReadOnly();
    if (VFS::Mount("ext3", "vda3", "/ext3") != VFS::MountResult::Done ||
        VFS::Mount("ext2", "vda6", "/ext2") != VFS::MountResult::Done)
    {
        Panic("Mounting the ext3 and ext2 partitions failed");
    }
    if (!MountedAs("/ext3", "ext3", "vda3", false) || !MountedAs("/ext2", "ext2", "vda6", false))
    {
        Panic("An ext3 or ext2 partition did not mount writable");
    }
    if (!ReadsAs("/ext3/hello.txt", "Hello from the ext3 partition.\n") ||
        !ReadsAs("/ext3/docs/readme.txt", "ext3 subdirectory file\n") ||
        !BigFileMatches("/ext3/big.txt", "ext3 line ", 3000) ||
        !LinkTargetIs("/ext3/link", "docs/readme.txt") ||
        !ListsWith("/ext3/docs", 1, "readme.txt", User::ModeRegular))
    {
        Panic("The ext3 partition read back different contents");
    }
    if (!Ext2FilesMatch())
    {
        Panic("The ext2 partition read back different contents");
    }

    if (boot_count == 1)
    {
        WriteVolumeFirstBoot("/ext3", data);
        WriteVolumeFirstBoot("/ext2", data);
    }
    else if (boot_count == 2)
    {
        CheckReplayedFile("/ext3", "periodic ext3\n");
        if (!ReadsAs("/ext2/periodic.txt", "periodic ext2\n") || !VFS::Remove("/ext2/periodic.txt"))
        {
            Panic("The ext2 partition lost the file the first boot's writeback synced");
        }
        ChangeVolumeSecondBoot("/ext3", data);
        ChangeVolumeSecondBoot("/ext2", data);
    }
    if (VFS::Unmount("/ext3") != VFS::MountResult::Done ||
        VFS::Unmount("/ext2") != VFS::MountResult::Done || VFS::IsDirectory("/ext2/docs"))
    {
        Panic("Unmounting the ext3 and ext2 partitions failed");
    }
}

// The second ext4 volume (vda5) mounted beside the root, which the shell part and the harness then
// check on disk: written like the ext3 and ext2 volumes, replayed by the second boot's mount.
void CheckSecondExt4(uint64_t boot_count, Ext2Data* data)
{
    char data_name[32];
    char root_name[32];
    char data_text[40];
    char root_text[40];
    if (!String::FormatTo(data_name, sizeof(data_name), "/data/boot{}.bin", boot_count) ||
        !String::FormatTo(root_name, sizeof(root_name), "/boot{}-root.txt", boot_count) ||
        !String::FormatTo(data_text, sizeof(data_text), "data volume boot {}\n", boot_count) ||
        !String::FormatTo(root_text, sizeof(root_text), "root boot {}\n", boot_count))
    {
        Panic("A second ext4 test name is too long");
    }
    if (VFS::Mount("ext4", "vda5", "/data") != VFS::MountResult::Done ||
        !MountedAs("/data", "ext4", "vda5", false) || !MountedAs("/", "ext4", "vda1", false))
    {
        Panic("The second ext4 volume did not mount beside the root");
    }
    if (!ReadsAs("/data/hello.txt", "Hello from the second ext4 partition.\n") ||
        !ReadsAs("/data/samples/hello.txt", "data volume\n") ||
        !ReadsAs("/samples/hello.txt", "Hello from the ext4 partition.\n"))
    {
        Panic("The two ext4 volumes read back each other's contents");
    }
    if (boot_count == 1)
    {
        WriteVolumeFirstBoot("/data", data);
    }
    else if (boot_count == 2)
    {
        CheckReplayedFile("/data", "periodic data\n");
        ChangeVolumeSecondBoot("/data", data);
    }
    if (!WriteNew(data_name, data_text, TextLength(data_text)) ||
        !WriteNew(root_name, root_text, TextLength(root_text)) || !ReadsAs(data_name, data_text) ||
        !ReadsAs(root_name, root_text))
    {
        Panic("Writing to both ext4 volumes failed");
    }
    if (VFS::Mount("ext4", "vda5", "/data2") != VFS::MountResult::Busy ||
        VFS::Mount("ext4", "vda1", "/data2") != VFS::MountResult::Busy ||
        VFS::Rename("/data/hello.txt", "/moved-hello.txt") ||
        VFS::LastError() != User::SyscallErrorCrossDevice ||
        VFS::Link("/data/hello.txt", "/linked-hello.txt") ||
        VFS::LastError() != User::SyscallErrorCrossDevice ||
        !ReadsAs("/data/hello.txt", "Hello from the second ext4 partition.\n"))
    {
        Panic("A volume mounted twice or a rename across volumes was not refused");
    }
    if (VFS::Unmount("/data") != VFS::MountResult::Done || VFS::IsDirectory("/data/samples"))
    {
        Panic("Unmounting the second ext4 volume failed");
    }
    char message[96];
    if (!String::FormatTo(message, sizeof(message),
                          "KERN/STORAGE: two ext4 volumes mounted at once; boot {}\n", boot_count))
    {
        Panic("Second ext4 message formatting failed");
    }
    Serial::Write(message);
}

bool FatFileMatches(uint64_t boot_count)
{
    CheckPersistentFile(boot_count);
    return true;
}

bool Ext2BigFileMatches(uint64_t)
{
    return BigFileMatches("/ext2/big.txt", "ext2 line ", 5000);
}

// /samples/extents.bin: 1 KiB blocks of 32-byte lines, every fourth block a hole.
bool ExtentsFileMatches(uint64_t)
{
    constexpr uint32_t Blocks = 2048;
    constexpr uint32_t BlockSize = 1024;
    constexpr uint32_t LineSize = 32;
    VFS::FileHandle file{};
    if (!VFS::Open("/samples/extents.bin", &file) || file.size != uint64_t{Blocks} * BlockSize)
    {
        VFS::Close(&file);
        return false;
    }
    bool matches = true;
    for (uint32_t block = 0; matches && block < Blocks; ++block)
    {
        char bytes[BlockSize];
        uint64_t length = 0;
        matches = VFS::Read(&file, bytes, BlockSize, &length) && length == BlockSize;
        for (uint32_t line = 0; matches && line < BlockSize / LineSize; ++line)
        {
            char expected[LineSize + 1] = "ext4 block 0000 line 00 extents\n";
            if (block % 4 == 3)
            {
                for (char& byte : expected)
                {
                    byte = '\0';
                }
            }
            else
            {
                uint32_t value = block;
                for (uint32_t digit = 0; digit < 4; ++digit)
                {
                    expected[14 - digit] = static_cast<char>('0' + value % 10);
                    value /= 10;
                }
                expected[21] = static_cast<char>('0' + line / 10);
                expected[22] = static_cast<char>('0' + line % 10);
            }
            for (uint32_t index = 0; matches && index < LineSize; ++index)
            {
                matches = bytes[line * LineSize + index] == expected[index];
            }
        }
    }
    VFS::Close(&file);
    return matches;
}

// Nothing else reads the disk while the storage test runs, so the counter moves only for these
// reads: a cold read must fetch at least the file's data sectors, the second must fetch none.
void CheckCachedRead(Filesystem::CoreDriver* volume, bool (*reads)(uint64_t), uint64_t boot_count,
                     uint64_t sectors)
{
    if (volume == nullptr)
    {
        Panic("A page cache check found no volume");
    }
    volume->InvalidateCache();
    const uint64_t cold_start = Storage::BootDisk()->Counters().read_sectors;
    if (!reads(boot_count))
    {
        Panic("A file read back different contents with a cold page cache");
    }
    const uint64_t warm_start = Storage::BootDisk()->Counters().read_sectors;
    const uint64_t hits = BlockDevice::Cache().Statistics().hits;
    if (warm_start - cold_start < sectors)
    {
        Panic("A cold read of a file did not read its sectors from the disk");
    }
    if (!reads(boot_count))
    {
        Panic("A file read back different contents from the page cache");
    }
    if (Storage::BootDisk()->Counters().read_sectors != warm_start)
    {
        Panic("A second read of a file went to the disk");
    }
    if (BlockDevice::Cache().Statistics().hits <= hits)
    {
        Panic("A second read of a file did not hit the page cache");
    }
}

// Before the writeback task starts. The ext2 volume is mounted read-only just for this check.
void CheckPageCache(uint64_t boot_count)
{
    if (!BlockDevice::CacheReady())
    {
        Panic("The storage test needs the page cache");
    }
    // 2 MiB of which a quarter is holes, which have no sectors.
    constexpr uint64_t ExtentsSectors = 3 * 2048 * 1024 / 4 / BlockDevice::SectorSize;
    // 200 lines of 24 to 26 bytes.
    constexpr uint64_t FatSectors = 9;
    // 5000 lines of 16 bytes.
    constexpr uint64_t Ext2Sectors = 5000 * 16 / BlockDevice::SectorSize;
    CheckCachedRead(Filesystem::Drivers::VolumeOf(VFS::MountedAt("/")), ExtentsFileMatches,
                    boot_count, ExtentsSectors);
    CheckCachedRead(Filesystem::Drivers::VolumeOf(VFS::MountedAt(FatPoint)), FatFileMatches,
                    boot_count, FatSectors);
    if (VFS::Mount("ext2", "vda6", "/ext2", Filesystem::MountMode::ReadOnly) !=
        VFS::MountResult::Done)
    {
        Panic("Mounting the ext2 partition for the page cache check failed");
    }
    CheckCachedRead(Filesystem::Drivers::VolumeOf(VFS::MountedAt("/ext2")), Ext2BigFileMatches,
                    boot_count, Ext2Sectors);
    if (VFS::Unmount("/ext2") != VFS::MountResult::Done)
    {
        Panic("Unmounting the ext2 partition after the page cache check failed");
    }
    char message[96];
    if (!String::FormatTo(message, sizeof(message),
                          "KERN/STORAGE: second read of a large file did no disk reads; boot {}\n",
                          boot_count))
    {
        Panic("Page cache message formatting failed");
    }
    Serial::Write(message);
}

// Frames are chained through directory frames of their own, so that taking every frame needs
// neither the heap nor a touch of each frame.
constexpr uint64_t DirectoryCapacity = 510;

struct FrameDirectory
{
    uint64_t next;
    uint64_t count;
    uint64_t frames[DirectoryCapacity];
};
static_assert(sizeof(FrameDirectory) == Memory::PageSize);

FrameDirectory* DirectoryAt(uint64_t hhdm_offset, uint64_t physical)
{
    return reinterpret_cast<FrameDirectory*>(static_cast<uintptr_t>(hhdm_offset + physical));
}

// Runs right after CheckPageCache, with its pages cached: taking every frame in the machine must
// empty the cache, nothing else may allocate meanwhile, and the cache must work afterwards.
void CheckCacheReclaim(uint64_t boot_count, uint64_t hhdm_offset)
{
    const uint64_t cached = BlockDevice::Cache().Statistics().pages;
    const uint64_t free_before = Memory::FreeFrameCount();
    uint64_t head = 0;
    uint64_t taken = 0;
    uint64_t frame = 0;
    while (Memory::AllocatePageFrame(&frame))
    {
        ++taken;
        FrameDirectory* const directory = head != 0 ? DirectoryAt(hhdm_offset, head) : nullptr;
        if (directory != nullptr && directory->count < DirectoryCapacity)
        {
            directory->frames[directory->count++] = frame;
        }
        else
        {
            FrameDirectory* const fresh = DirectoryAt(hhdm_offset, frame);
            fresh->next = head;
            fresh->count = 0;
            head = frame;
        }
    }
    const uint64_t left = BlockDevice::Cache().Statistics().pages;
    while (head != 0)
    {
        const FrameDirectory* const directory = DirectoryAt(hhdm_offset, head);
        const uint64_t next = directory->next;
        for (uint64_t index = 0; index < directory->count; ++index)
        {
            Memory::FreePageFrame(directory->frames[index]);
        }
        Memory::FreePageFrame(head);
        head = next;
    }
    // The file's data sectors alone are 3 of every 4 KiB.
    if (cached < 384 || taken + 32 < free_before + cached)
    {
        Panic("Taking every frame did not reclaim the page cache");
    }
    if (left != 0 || Memory::FreeFrameCount() != free_before + cached)
    {
        Panic("The page cache kept pages or frames leaked while memory was exhausted");
    }
    if (!ExtentsFileMatches(boot_count))
    {
        Panic("A file read back different contents after the page cache was reclaimed");
    }
    char message[96];
    if (!String::FormatTo(message, sizeof(message),
                          "KERN/STORAGE: allocation reclaimed the page cache; boot {}\n",
                          boot_count))
    {
        Panic("Reclaim message formatting failed");
    }
    Serial::Write(message);
}

} // namespace

// Each boot reads the previous boot's count from the scratch sector, so running twice on one disk
// image shows that writes persist across a restart.
void RunStorageTests(uint64_t hhdm_offset)
{
    uint8_t sector[BlockDevice::SectorSize];
    if (!BlockDevice::ReadSector(ScratchSector, sector))
    {
        Panic("Could not read the storage scratch sector");
    }
    uint64_t boot_count = 0;
    bool has_count = true;
    for (uint32_t index = 0; index < sizeof(BootCountMagic); ++index)
    {
        has_count = has_count && sector[index] == static_cast<uint8_t>(BootCountMagic[index]);
    }
    if (has_count)
    {
        for (uint32_t index = 0; index < sizeof(uint64_t); ++index)
        {
            boot_count |= static_cast<uint64_t>(sector[sizeof(BootCountMagic) + index])
                          << (8 * index);
        }
    }
    ++boot_count;

    constexpr uint32_t PatternStart = sizeof(BootCountMagic) + sizeof(uint64_t);
    for (uint32_t index = 0; index < sizeof(BootCountMagic); ++index)
    {
        sector[index] = static_cast<uint8_t>(BootCountMagic[index]);
    }
    for (uint32_t index = 0; index < sizeof(uint64_t); ++index)
    {
        sector[sizeof(BootCountMagic) + index] = static_cast<uint8_t>(boot_count >> (8 * index));
    }
    for (uint32_t index = PatternStart; index < BlockDevice::SectorSize; ++index)
    {
        sector[index] = PatternByte(index, boot_count);
    }
    if (!BlockDevice::WriteSector(ScratchSector, sector))
    {
        Panic("Could not write the storage scratch sector");
    }
    if (BlockDevice::WriteSector(BlockDevice::SectorCount(), sector))
    {
        Panic("A write past the end of the disk succeeded");
    }

    uint8_t read_back[BlockDevice::SectorSize];
    if (!BlockDevice::ReadSector(ScratchSector, read_back))
    {
        Panic("Could not read back the storage scratch sector");
    }
    for (uint32_t index = 0; index < BlockDevice::SectorSize; ++index)
    {
        if (read_back[index] != sector[index])
        {
            Panic("Storage scratch sector read back different data");
        }
    }

    MountFat16();
    RunFileTests(boot_count);
    const Memory::HeapObject<Ext2Data> data;
    if (!data)
    {
        Panic("No memory for the ext2, ext3 and ext4 write tests");
    }
    FillExt2Data(data->bytes);
    CheckRootFile();
    CheckPageCache(boot_count);
    CheckCacheReclaim(boot_count, hhdm_offset);
    CheckRoot(boot_count, &*data);
    CheckEtc(boot_count);
    CheckExt3AndExt2(boot_count, &*data);
    CheckSecondExt4(boot_count, &*data);
    CheckRemount(boot_count, &*data);
    CheckRootRemount(boot_count);
    if (VFS::Unmount(FatPoint) != VFS::MountResult::Done)
    {
        Panic("Unmounting the FAT16 partition failed");
    }

    char message[128];
    if (!String::FormatTo(message, sizeof(message),
                          "KERN/STORAGE: sector, FAT16, ext2, ext3 and ext4 file writes verified; "
                          "boot count {}\n",
                          boot_count))
    {
        Panic("Storage test message formatting failed");
    }
    Serial::Write(message);
}

void RunNetworkTests()
{
    if (!Network::IsUp())
    {
        Panic("Network test needs the virtio-net device");
    }
    // QEMU's user-mode gateway; this runs before init's DHCP client, so the request goes out from
    // 0.0.0.0.
    const Network::IpAddress gateway = Network::MakeIpAddress(Network::MakeIpv4(10, 0, 2, 2));
    Network::MacAddress gateway_mac;
    if (!Network::Resolve(gateway, &gateway_mac))
    {
        Panic("ARP got no answer from the gateway");
    }
    Network::MacAddress cached_mac;
    const uint64_t before = Time::TickCount();
    if (!Network::Resolve(gateway, &cached_mac) || !(cached_mac == gateway_mac) ||
        Time::TickCount() - before > 1)
    {
        Panic("ARP did not cache the gateway");
    }
    char mac[Network::FormattedMacLength];
    char address[Network::FormattedIpv4Length];
    Network::FormatMac(gateway_mac, mac);
    Network::FormatIpv4(Network::ToIpv4(gateway), address);
    char message[128];
    if (!String::FormatTo(message, sizeof(message), "KERN/NETWORK: ARP resolved gateway {} to {}\n",
                          static_cast<const char*>(address), static_cast<const char*>(mac)))
    {
        Panic("Network test message formatting failed");
    }
    Serial::Write(message);

    // QEMU's user-mode network advertises fec0::/64 and answers for fec0::2.
    Network::Ipv6Configuration ipv6;
    Network::ReadIpv6Configuration(&ipv6);
    if (Network::IsUnspecified(ipv6.global) || Network::IsUnspecified(ipv6.router))
    {
        Panic("IPv6 autoconfiguration got no router advertisement");
    }
    Network::IpAddress host = ipv6.global;
    for (size_t index = 8; index < sizeof(host.bytes); ++index)
    {
        host.bytes[index] = 0;
    }
    host.bytes[15] = 2;
    Network::MacAddress host_mac;
    if (!Network::Resolve(host, &host_mac))
    {
        Panic("Neighbor discovery got no answer from the host");
    }
    char ipv6_address[Network::FormattedIpv6Length];
    Network::FormatMac(host_mac, mac);
    Network::FormatIpv6(host, ipv6_address);
    if (!String::FormatTo(message, sizeof(message), "KERN/NETWORK: NDP resolved {} to {}\n",
                          static_cast<const char*>(ipv6_address), static_cast<const char*>(mac)))
    {
        Panic("Network test message formatting failed");
    }
    Serial::Write(message);
}

namespace
{

constexpr uint32_t ConsoleReportsPerSecond = 20;
constexpr size_t ConsoleReportLength = 192;
static_assert(Console::Count == 4);

void FormatConsoleReport(char* report)
{
    char names[Console::Count][33];
    for (uint32_t console = 0; console < Console::Count; ++console)
    {
        Process::ForegroundProgramName(Console::Terminal(console)->ForegroundGroup(),
                                       names[console], sizeof(names[console]));
    }
    if (!String::FormatTo(report, ConsoleReportLength,
                          "KERN/I: Consoles: tty{} shown; {}, {}, {}, {}", Console::Shown() + 1,
                          static_cast<const char*>(names[0]), static_cast<const char*>(names[1]),
                          static_cast<const char*>(names[2]), static_cast<const char*>(names[3])))
    {
        Panic("Console report formatting failed");
    }
}

uint64_t ConsoleReportTask(void*)
{
    char previous[ConsoleReportLength] = {};
    const uint64_t interval = Time::TicksPerSecond() / ConsoleReportsPerSecond;
    for (;;)
    {
        char report[ConsoleReportLength] = {};
        FormatConsoleReport(report);
        if (memcmp(report, previous, sizeof(report)) != 0)
        {
            Console::WriteSerialLine(report);
            memcpy(previous, report, sizeof(previous));
        }
        Scheduler::SleepUntil(Time::TickCount() + (interval == 0 ? 1 : interval));
    }
}

} // namespace

void StartConsoleReports()
{
    Scheduler::TaskId task;
    if (!Scheduler::CreateTask(ConsoleReportTask, nullptr, &task))
    {
        Panic("Could not start the console report task");
    }
}

namespace
{

constexpr uint32_t UsbStorageWaitTicks = 1500;
constexpr uint32_t UsbStorageSettleTicks = 5;
constexpr uint32_t UsbStorageSpanSectors = 256;

void UsbStorageFail(const char* what)
{
    Serial::Write("KERN/USBSTORAGE: FAILED ");
    Serial::Write(what);
    Serial::Write("\n");
    Panic("USB storage test failed");
}

void FillPattern(uint8_t* buffer, uint64_t length, uint32_t seed)
{
    for (uint64_t index = 0; index < length; ++index)
    {
        buffer[index] = static_cast<uint8_t>((index * 7 + seed + (index >> 8)) & 0xFF);
    }
}

constexpr const char UsbMountPoint[] = "/usb";

// The worker opens a drive's volumes after the probe registers its disk.
void WaitForUsbVolumes()
{
    for (uint32_t waited = 0; waited < UsbStorageWaitTicks; waited += UsbStorageSettleTicks)
    {
        const VFS::MountResult result = VFS::Mount("fat16", "sda1", UsbMountPoint);
        if (result == VFS::MountResult::Done)
        {
            if (VFS::Unmount(UsbMountPoint) != VFS::MountResult::Done)
            {
                UsbStorageFail("unmounting sda1 before the test");
            }
            return;
        }
        if (result != VFS::MountResult::NotFound && result != VFS::MountResult::UnknownType)
        {
            UsbStorageFail("sda1 could not be mounted");
        }
        Scheduler::SleepUntil(Time::TickCount() + UsbStorageSettleTicks);
    }
    UsbStorageFail("the drive's volumes were not opened");
}

void CheckUsbVolumes()
{
    WaitForUsbVolumes();
    char text[Procfs::MaximumPartitionsFileSize] = {};
    VFS::FileHandle file;
    uint64_t length = 0;
    if (!VFS::Open("/proc/partitions", &file) || !VFS::Read(&file, text, sizeof(text) - 1, &length))
    {
        UsbStorageFail("reading /proc/partitions");
    }
    VFS::Close(&file);
    text[length] = '\0';
    for (const char* line = text; *line != '\0';)
    {
        char buffer[96];
        size_t used = 0;
        while (*line != '\0' && *line != '\n' && used + 1 < sizeof(buffer))
        {
            buffer[used++] = *line++;
        }
        buffer[used] = '\0';
        line += *line == '\n' ? 1 : 0;
        Serial::Write("KERN/USBSTORAGE: partitions: ");
        Serial::Write(buffer);
        Serial::Write("\n");
    }
    if (VFS::Mount("fat16", "/dev/sda1", UsbMountPoint) != VFS::MountResult::Done ||
        !ReadsAs("/usb/USBFILE.TXT", "fat16 on a stick\n") ||
        VFS::Unmount(UsbMountPoint) != VFS::MountResult::Done)
    {
        UsbStorageFail("the FAT16 volume sda1 did not mount and read");
    }
    Serial::Write("KERN/USBSTORAGE: sda1 mounted, read and unmounted\n");
    if (VFS::Mount("ext2", "sda2", UsbMountPoint, Filesystem::MountMode::ReadOnly) !=
            VFS::MountResult::Done ||
        !ReadsAs("/usb/hello.txt", "Hello from the ext2 partition.\n") ||
        VFS::Unmount(UsbMountPoint) != VFS::MountResult::Done)
    {
        UsbStorageFail("the ext2 volume sda2 did not mount and read");
    }
    Serial::Write("KERN/USBSTORAGE: sda2 mounted, read and unmounted\n");
}

uint64_t UsbStorageTask(void*)
{
    Storage::Disk* disk = nullptr;
    for (uint32_t waited = 0; disk == nullptr && waited < UsbStorageWaitTicks;
         waited += UsbStorageSettleTicks)
    {
        disk = Storage::Acquire("sda");
        if (disk == nullptr)
        {
            Scheduler::SleepUntil(Time::TickCount() + UsbStorageSettleTicks);
        }
    }
    if (disk == nullptr)
    {
        UsbStorageFail("no USB drive was probed");
    }
    CheckUsbVolumes();
    const Storage::DiskInfo info = disk->Info();
    const Storage::DiskCounters before = disk->Counters();
    char line[96];
    if (!String::FormatTo(line, sizeof(line), "KERN/USBSTORAGE: {} {} sectors of {} bytes\n",
                          disk->Name(), info.sector_count, info.sector_size))
    {
        UsbStorageFail("formatting");
    }
    Serial::Write(line);
    if (info.sector_count < UsbStorageSpanSectors + 2 || info.sector_size > 4096)
    {
        UsbStorageFail("the drive is too small");
    }
    const uint64_t last = info.sector_count - 1;
    const uint32_t size = info.sector_size;
    const uint64_t span_bytes = static_cast<uint64_t>(UsbStorageSpanSectors) * size;
    auto* pattern = new uint8_t[span_bytes];
    auto* readback = new uint8_t[span_bytes];

    FillPattern(pattern, size, 1);
    if (!disk->Write(last, {pattern, size}) || !disk->Flush())
    {
        UsbStorageFail("writing the last sector");
    }
    if (!disk->Read(last, {readback, size}))
    {
        UsbStorageFail("reading the last sector");
    }
    for (uint32_t index = 0; index < size; ++index)
    {
        if (readback[index] != pattern[index])
        {
            UsbStorageFail("the last sector differs");
        }
    }
    Serial::Write("KERN/USBSTORAGE: last sector written and read back\n");

    const auto past_end = disk->Read(info.sector_count, {readback, size});
    const auto straddle = disk->Write(last, {pattern, 2 * static_cast<uint64_t>(size)});
    if (past_end || past_end.error() != FeatherDisk::Error::InvalidArgument || straddle ||
        straddle.error() != FeatherDisk::Error::InvalidArgument)
    {
        UsbStorageFail("a transfer past the end was not refused");
    }
    Serial::Write("KERN/USBSTORAGE: transfer past the end refused\n");

    // The drive's unused tail, below the last sector: the shell session owns the volumes.
    const uint64_t span_start = last - UsbStorageSpanSectors;
    FillPattern(pattern, span_bytes, 2);
    if (!disk->Write(span_start, {pattern, span_bytes}) ||
        !disk->Read(span_start, {readback, span_bytes}))
    {
        UsbStorageFail("the multi-command transfer");
    }
    for (uint64_t index = 0; index < span_bytes; ++index)
    {
        if (readback[index] != pattern[index])
        {
            UsbStorageFail("the multi-command transfer differs");
        }
    }
    Serial::Write("KERN/USBSTORAGE: multi-command transfer matched\n");

    const Storage::DiskCounters counters = disk->Counters();
    const uint64_t expected_read = 1 + UsbStorageSpanSectors;
    const uint64_t expected_written = 1 + UsbStorageSpanSectors;
    if (counters.read_sectors - before.read_sectors != expected_read ||
        counters.written_sectors - before.written_sectors != expected_written ||
        counters.flushes - before.flushes != 1)
    {
        UsbStorageFail("the disk's counters are wrong");
    }
    Serial::Write("KERN/USBSTORAGE: counters matched\n");
    delete[] pattern;
    delete[] readback;
    disk->Release();
    Serial::Write("KERN/USBSTORAGE: tests passed\n");
    return 0;
}

} // namespace

void StartUsbStorageTests()
{
    Scheduler::TaskId task;
    if (!Scheduler::CreateTask(UsbStorageTask, nullptr, &task))
    {
        Panic("Could not start the USB storage test task");
    }
}

namespace
{

constexpr uint32_t ControllerWaitTicks = 1500;
constexpr uint32_t ControllerSettleTicks = 5;
constexpr uint32_t ControllerSpanSectors = 1024;
constexpr const char ControllerMountPoint[] = "/nvme";

// The NVMe and AHCI tests run the same checks on a disk made from the same image; only the names
// and the way to reach the driver's command counters differ.
struct ControllerTest
{
    const char* tag;
    const char* disk;
    const char* volumes[4];
    const char* mounted;
    const char* absent;
    uint64_t (*write_and_flush_commands)(Storage::Disk& disk);
};

uint64_t NvmeCommands(Storage::Disk& disk)
{
    const Storage::Nvme::Controller& controller =
        static_cast<Storage::Nvme::Namespace&>(disk.Driver()).Owner();
    return controller.write_commands() + controller.flush_commands();
}

uint64_t AhciCommands(Storage::Disk& disk)
{
    const auto& port = static_cast<Storage::Ahci::Port&>(disk.Driver());
    return port.write_commands() + port.flush_commands();
}

constexpr ControllerTest NvmeTest = {
    "NVME",
    "nvme0n1",
    {"nvme0n1p1", "nvme0n1p2", "nvme0n1p3", "nvme0n1p4"},
    "nvme0n1p1 to p4 mounted, read and unmounted",
    "no NVMe namespace was probed",
    NvmeCommands,
};

constexpr ControllerTest AhciTest = {
    "AHCI",
    "sda",
    {"sda1", "sda2", "sda3", "sda4"},
    "sda1 to sda4 mounted, read and unmounted",
    "no AHCI disk was probed",
    AhciCommands,
};

void Report(const ControllerTest& test, const char* prefix, const char* text)
{
    Serial::Write("KERN/");
    Serial::Write(test.tag);
    Serial::Write(": ");
    Serial::Write(prefix);
    Serial::Write(text);
    Serial::Write("\n");
}

void ControllerFail(const ControllerTest& test, const char* what)
{
    Report(test, "FAILED ", what);
    Panic("Controller test failed");
}

bool MountsAndReads(const char* type, const char* source, const char* path, const char* expected,
                    Filesystem::MountMode mode)
{
    return VFS::Mount(type, source, ControllerMountPoint, mode) == VFS::MountResult::Done &&
           ReadsAs(path, expected) && VFS::Unmount(ControllerMountPoint) == VFS::MountResult::Done;
}

Storage::Disk* WaitForControllerDisk(const ControllerTest& test)
{
    Storage::Disk* disk = nullptr;
    for (uint32_t waited = 0; disk == nullptr && waited < ControllerWaitTicks;
         waited += ControllerSettleTicks)
    {
        disk = Storage::Acquire(test.disk);
        if (disk == nullptr)
        {
            Scheduler::SleepUntil(Time::TickCount() + ControllerSettleTicks);
        }
    }
    if (disk == nullptr)
    {
        ControllerFail(test, test.absent);
    }
    return disk;
}

void WaitForControllerVolumes(const ControllerTest& test)
{
    for (uint32_t waited = 0; waited < ControllerWaitTicks; waited += ControllerSettleTicks)
    {
        const VFS::MountResult result = VFS::Mount("ext4", test.volumes[3], ControllerMountPoint,
                                                   Filesystem::MountMode::ReadOnly);
        if (result == VFS::MountResult::Done)
        {
            if (VFS::Unmount(ControllerMountPoint) != VFS::MountResult::Done)
            {
                ControllerFail(test, "unmounting the last volume before the test");
            }
            return;
        }
        if (result != VFS::MountResult::NotFound && result != VFS::MountResult::UnknownType)
        {
            ControllerFail(test, "the last volume could not be mounted");
        }
        Scheduler::SleepUntil(Time::TickCount() + ControllerSettleTicks);
    }
    ControllerFail(test, "the disk's volumes were not opened");
}

void CheckControllerVolumes(const ControllerTest& test)
{
    WaitForControllerVolumes(test);
    char text[Procfs::MaximumPartitionsFileSize] = {};
    VFS::FileHandle file;
    uint64_t length = 0;
    if (!VFS::Open("/proc/partitions", &file) || !VFS::Read(&file, text, sizeof(text) - 1, &length))
    {
        ControllerFail(test, "reading /proc/partitions");
    }
    VFS::Close(&file);
    text[length] = '\0';
    for (const char* line = text; *line != '\0';)
    {
        char buffer[96];
        size_t used = 0;
        while (*line != '\0' && *line != '\n' && used + 1 < sizeof(buffer))
        {
            buffer[used++] = *line++;
        }
        buffer[used] = '\0';
        line += *line == '\n' ? 1 : 0;
        Report(test, "partitions: ", buffer);
    }
    constexpr Filesystem::MountMode ReadOnly = Filesystem::MountMode::ReadOnly;
    if (!MountsAndReads("fat16", test.volumes[0], "/nvme/NVME.TXT", "fat16 on nvme\n", ReadOnly))
    {
        ControllerFail(test, "the FAT16 volume did not mount and read");
    }
    if (!MountsAndReads("ext2", test.volumes[1], "/nvme/hello.txt",
                        "Hello from the ext2 partition.\n", ReadOnly))
    {
        ControllerFail(test, "the ext2 volume did not mount and read");
    }
    if (!MountsAndReads("ext3", test.volumes[2], "/nvme/hello.txt",
                        "Hello from the ext3 partition.\n", ReadOnly))
    {
        ControllerFail(test, "the ext3 volume did not mount and read");
    }
    if (!MountsAndReads("ext4", test.volumes[3], "/nvme/hello.txt",
                        "Hello from the second ext4 partition.\n", ReadOnly))
    {
        ControllerFail(test, "the ext4 volume did not mount and read");
    }
    Report(test, "", test.mounted);
}

uint64_t ControllerTask(void* context)
{
    const ControllerTest& test = *static_cast<const ControllerTest*>(context);
    Storage::Disk* disk = WaitForControllerDisk(test);
    CheckControllerVolumes(test);
    const Storage::DiskInfo info = disk->Info();
    const Storage::DiskCounters before = disk->Counters();
    char line[96];
    if (!String::FormatTo(line, sizeof(line), "{} {} sectors of {} bytes", disk->Name(),
                          info.sector_count, info.sector_size))
    {
        ControllerFail(test, "formatting");
    }
    Report(test, "", line);
    if (info.sector_count < ControllerSpanSectors + 2 || info.sector_size > 4096 || info.read_only)
    {
        ControllerFail(test, "the disk is too small or read-only");
    }
    const uint64_t last = info.sector_count - 1;
    const uint32_t size = info.sector_size;
    const uint64_t span_bytes = static_cast<uint64_t>(ControllerSpanSectors) * size;
    auto* pattern = new uint8_t[span_bytes];
    auto* readback = new uint8_t[span_bytes];

    FillPattern(pattern, size, 1);
    if (!disk->Write(last, {pattern, size}) || !disk->Flush())
    {
        ControllerFail(test, "writing the last sector");
    }
    if (!disk->Read(last, {readback, size}))
    {
        ControllerFail(test, "reading the last sector");
    }
    for (uint32_t index = 0; index < size; ++index)
    {
        if (readback[index] != pattern[index])
        {
            ControllerFail(test, "the last sector differs");
        }
    }
    Report(test, "", "last sector written and read back");

    const auto past_end = disk->Read(info.sector_count, {readback, size});
    const auto straddle = disk->Write(last, {pattern, 2 * static_cast<uint64_t>(size)});
    if (past_end || past_end.error() != FeatherDisk::Error::InvalidArgument || straddle ||
        straddle.error() != FeatherDisk::Error::InvalidArgument)
    {
        ControllerFail(test, "a transfer past the end was not refused");
    }
    Report(test, "", "transfer past the end refused");

    // The image's free tail, below the last sector: the shell session owns the volumes.
    const uint64_t span_start = last - ControllerSpanSectors;
    FillPattern(pattern, span_bytes, 2);
    if (!disk->Write(span_start, {pattern, span_bytes}) ||
        !disk->Read(span_start, {readback, span_bytes}))
    {
        ControllerFail(test, "the multi-command transfer");
    }
    for (uint64_t index = 0; index < span_bytes; ++index)
    {
        if (readback[index] != pattern[index])
        {
            ControllerFail(test, "the multi-command transfer differs");
        }
    }
    Report(test, "", "multi-command transfer matched");

    const Storage::DiskCounters counters = disk->Counters();
    const uint64_t expected = 1 + ControllerSpanSectors;
    if (counters.read_sectors - before.read_sectors != expected ||
        counters.written_sectors - before.written_sectors != expected ||
        counters.flushes - before.flushes != 1)
    {
        ControllerFail(test, "the disk's counters are wrong");
    }
    Report(test, "", "counters matched");
    delete[] pattern;
    delete[] readback;
    disk->Release();
    Report(test, "", "tests passed");
    return 0;
}

void StartControllerTest(const ControllerTest& test)
{
    Scheduler::TaskId task;
    if (!Scheduler::CreateTask(ControllerTask, const_cast<ControllerTest*>(&test), &task))
    {
        Panic("Could not start the controller test task");
    }
}

} // namespace

void StartNvmeTests()
{
    StartControllerTest(NvmeTest);
}

void StartAhciTests()
{
    StartControllerTest(AhciTest);
}

namespace
{

void PolicyFail(const char* what)
{
    Serial::Write("KERN/STORAGEPOLICY: FAILED ");
    Serial::Write(what);
    Serial::Write("\n");
    Panic("Storage policy test failed");
}

bool CreateRefused(const char* type, const char* source)
{
    if (VFS::Mount(type, source, ControllerMountPoint, Filesystem::MountMode::ReadWrite) !=
        VFS::MountResult::Done)
    {
        return false;
    }
    VFS::FileHandle file;
    const bool created = VFS::Create("/nvme/policy.txt", &file);
    if (created)
    {
        VFS::Close(&file);
    }
    return !created && VFS::Unmount(ControllerMountPoint) == VFS::MountResult::Done;
}

void CheckPolicy(const ControllerTest& test)
{
    Storage::Disk* disk = WaitForControllerDisk(test);
    WaitForControllerVolumes(test);
    const Storage::DiskInfo info = disk->Info();
    if (!info.read_only || info.read_only_reason != Storage::ReadOnlyReason::Policy)
    {
        PolicyFail("a disk is not read-only by the policy");
    }
    char line[64];
    if (!String::FormatTo(line, sizeof(line), "KERN/STORAGEPOLICY: {} is read-only by the policy\n",
                          test.disk))
    {
        PolicyFail("formatting");
    }
    Serial::Write(line);

    if (!CreateRefused("fat16", test.volumes[0]) || !CreateRefused("ext2", test.volumes[1]) ||
        !CreateRefused("ext3", test.volumes[2]) || !CreateRefused("ext4", test.volumes[3]))
    {
        PolicyFail("a read-write mount took a file");
    }
    Serial::Write("KERN/STORAGEPOLICY: no volume took a file\n");

    auto* sector = new uint8_t[info.sector_size];
    FillPattern(sector, info.sector_size, 3);
    if (disk->Write(info.sector_count - 1, {sector, info.sector_size}) || !disk->Flush())
    {
        PolicyFail("a write through the disk was not refused or a flush failed");
    }
    delete[] sector;
    Serial::Write("KERN/STORAGEPOLICY: a write through the disk refused\n");

    if (test.write_and_flush_commands(*disk) != 0 || disk->Counters().written_sectors != 0)
    {
        PolicyFail("the controller was sent a write or a flush command");
    }
    Serial::Write("KERN/STORAGEPOLICY: no write or flush command was sent\n");
    disk->Release();
}

uint64_t StoragePolicyTask(void*)
{
    CheckPolicy(NvmeTest);
    CheckPolicy(AhciTest);
    Serial::Write("KERN/STORAGEPOLICY: tests passed\n");
    return 0;
}

} // namespace

void StartStoragePolicyTests()
{
    Scheduler::TaskId task;
    if (!Scheduler::CreateTask(StoragePolicyTask, nullptr, &task))
    {
        Panic("Could not start the storage policy test task");
    }
}

namespace
{

// T7's samples, with the bar widths and stages cycling through them, then a few more pairs so
// every bar meets a late stage and the last picture is among them.
constexpr uint32_t SplashSamples[] = {0, 8, 17, 28, 45, 52, 57, 58, 75, 95, 104, 110, 115};
constexpr uint32_t SplashBars[] = {26, 84, 141, 194, 220};
constexpr BootPicture::State SplashExtraStates[] = {
    {115, 220, BootPicture::Stage::Desktop},
    {28, 194, BootPicture::Stage::Desktop},
    {75, 26, BootPicture::Stage::Services},
    {45, 141, BootPicture::Stage::Desktop},
};
constexpr uint64_t SplashHoldSeconds = 30;

std::atomic<bool> splash_byte_arrived = false;

bool TakeSplashByte(char)
{
    splash_byte_arrived.store(true, std::memory_order_release);
    return true;
}

bool WaitForSplashByte()
{
    const uint64_t limit = Time::TickCount() + SplashHoldSeconds * Time::TicksPerSecond();
    while (!splash_byte_arrived.exchange(false, std::memory_order_acq_rel))
    {
        if (Time::TickCount() >= limit)
        {
            return false;
        }
        Scheduler::SleepUntil(Time::TickCount() + 1);
    }
    return true;
}

bool HoldSplashState(const BootPicture::State& state)
{
    if (!Console::SplashTestHold(state))
    {
        Console::WriteSerialLine("KERN/SPLASH: no splash is up");
        return false;
    }
    char line[64];
    if (!String::FormatTo(line, sizeof(line), "KERN/SPLASH: holding {} {} {}", state.sample,
                          state.bar, static_cast<uint32_t>(state.stage)))
    {
        Panic("Splash hold line formatting failed");
    }
    Console::WriteSerialLine(line);
    if (!WaitForSplashByte())
    {
        Console::WriteSerialLine("KERN/SPLASH: no byte arrived");
        return false;
    }
    return true;
}

} // namespace

void RunSplashHolds()
{
    Console::SplashTestSkipWindow();
    Input::SetSerialSink(TakeSplashByte);
    bool going = HoldSplashState({0, 0, BootPicture::Stage::Processors});
    uint32_t index = 0;
    for (const uint32_t sample : SplashSamples)
    {
        if (!going)
        {
            break;
        }
        going = HoldSplashState({sample, SplashBars[index % 5],
                                 static_cast<BootPicture::Stage>(index % BootPicture::StageCount)});
        ++index;
    }
    for (const BootPicture::State& state : SplashExtraStates)
    {
        if (!going)
        {
            break;
        }
        going = HoldSplashState(state);
    }
    Console::SplashTestRelease();
    Input::SetSerialSink(nullptr);
    Console::WriteSerialLine("KERN/SPLASH: holds done");
}

namespace
{

constexpr uint64_t SplashKeysHoldSeconds = 90;
// Longer than the animation and the 3 s stall together, so the stall comes first.
constexpr uint64_t SplashStallSpinSeconds = 12;
constexpr uint64_t SplashStallSettleSeconds = 3;

// 0x10 panics; 0x11 first leaves console 0 in the alternate screen, reverse video, hidden cursor
// and the middle of a CSI whose final byte would turn the reason's first letter into an erase;
// 0x12 panics here while an IPI makes another CPU panic.
bool PanicOnSinkByte(char byte)
{
    if (byte == 0x11)
    {
        static constexpr char Messy[] = "\x1b[?1049h\x1b[7m\x1b[?25l\x1b[3";
        Console::Terminal()->Write(Messy, sizeof(Messy) - 1);
        // Serial gets the same bytes, so the host's escape-code filter would take the panic line's
        // first letter; it gets the missing final byte alone, and the screen does not.
        Serial::Write("m");
    }
    if (byte == 0x12)
    {
        Smp::TestPanicOnNextIpi();
        Arch::Interrupts::SendIpi(1);
    }
    if (byte == 0x10 || byte == 0x11 || byte == 0x12)
    {
        Panic("Late panic test");
    }
    return false;
}

} // namespace

void RunSplashKeysHold()
{
    uint32_t width;
    uint32_t height;
    Console::DisplaySize(&width, &height);
    Input::SetSerialSink(TakeSplashByte);
    const BootPicture::Layout layout = BootPicture::MakeLayout(width, height);
    if (!Console::SplashTestHold(BootPicture::FinalState(layout)))
    {
        Console::WriteSerialLine("KERN/SPLASH: no splash is up");
    }
    else
    {
        Console::WriteSerialLine("KERN/SPLASH: holding keys");
        const uint64_t limit = Time::TickCount() + SplashKeysHoldSeconds * Time::TicksPerSecond();
        while (!splash_byte_arrived.exchange(false, std::memory_order_acq_rel) &&
               Time::TickCount() < limit)
        {
            Scheduler::SleepUntil(Time::TickCount() + 1);
        }
    }
    char queued[48];
    if (String::FormatTo(queued, sizeof(queued), "KERN/SPLASH: tty1 queued {}",
                         Console::Terminal()->QueuedBytes()))
    {
        Console::WriteSerialLine(queued);
    }
    Console::SplashTestRelease();
    Input::SetSerialSink(nullptr);
    Console::WriteSerialLine("KERN/SPLASH: keys done");
}

namespace
{

constexpr char HandoverOpenByte = 0x15;

bool OpenHandoverGate(char byte)
{
    if (byte != HandoverOpenByte)
    {
        return false;
    }
    Console::SplashTestGateOwnerEnd(false);
    return true;
}

} // namespace

void ArmSplashHandoverGate()
{
    Console::SplashTestGateOwnerEnd(true);
    Input::SetSerialSink(OpenHandoverGate);
}

void RunSplashStallSpin()
{
    const uint64_t limit = Time::TickCount() + SplashStallSpinSeconds * Time::TicksPerSecond();
    while (Console::SplashUp() && Time::TickCount() < limit)
    {
        Sync::CpuRelax();
    }
    // The console stays as the stall left it for a screendump.
    const uint64_t settled = Time::TickCount() + SplashStallSettleSeconds * Time::TicksPerSecond();
    while (Time::TickCount() < settled)
    {
        Sync::CpuRelax();
    }
}

void RunPanicEarly()
{
    const uint64_t frequency = Arch::FineCounter::Frequency();
    if (frequency != 0)
    {
        const uint64_t start = Arch::FineCounter::Read();
        for (uint64_t spin = 0; spin < Smp::PanicSpinLimit; ++spin)
        {
            Sync::CpuRelax();
        }
        char line[96];
        if (String::FormatTo(line, sizeof(line), "KERN/PANICTEST: {} spins took {} us",
                             Smp::PanicSpinLimit,
                             (Arch::FineCounter::Read() - start) * 1000000 / frequency))
        {
            Console::WriteSerialLine(line);
        }
    }
    Panic("Early panic test");
}

void ArmLatePanic()
{
    Input::SetSerialSink(PanicOnSinkByte);
}

namespace
{

constexpr uint16_t EduVendor = 0x1234;
constexpr uint16_t EduDevice = 0x11E8;
constexpr uint32_t EduIdentification = 0x00;
constexpr uint32_t EduLiveness = 0x04;
constexpr uint32_t EduInterruptStatus = 0x24;
constexpr uint32_t EduRaiseInterrupt = 0x60;
constexpr uint32_t EduAcknowledgeInterrupt = 0x64;
constexpr uint32_t EduDmaSource = 0x80;
constexpr uint32_t EduDmaDestination = 0x88;
constexpr uint32_t EduDmaCount = 0x90;
constexpr uint32_t EduDmaCommand = 0x98;
constexpr uint32_t EduDmaRun = 1U << 0;
constexpr uint32_t EduDmaToHost = 1U << 1;
constexpr uint64_t EduDmaWindow = 0x40000;
constexpr uint64_t EduInterruptWaitTicks = 300;
#if defined(ARCH_x86_64)
// edu masks DMA addresses to 28 bits unless told otherwise.
constexpr uint64_t EduDmaLimit = 256ULL << 20;
#else
// virt's RAM starts at 1 GiB, so the harness widens edu's mask to 32 bits.
constexpr uint64_t EduDmaLimit = 4ULL << 30;
#endif

struct EduFinder
{
    Pci::Function function;
    bool found;
};

bool FindEdu(const Pci::Function& function, void* context)
{
    auto* finder = static_cast<EduFinder*>(context);
    if (function.vendor != EduVendor || function.device != EduDevice)
    {
        return true;
    }
    finder->function = function;
    finder->found = true;
    return false;
}

std::atomic<uint32_t> edu_interrupt_count = 0;

void OnEduInterrupt(void*)
{
    edu_interrupt_count.fetch_add(1);
}

volatile uint32_t& EduRegister(uintptr_t base, uint32_t offset)
{
    return *reinterpret_cast<volatile uint32_t*>(base + offset);
}

// A level-triggered line fires again as soon as the handler returns, so it has to quiet edu.
void OnEduLevelInterrupt(void* context)
{
    const uintptr_t base = *static_cast<uintptr_t*>(context);
    EduRegister(base, EduAcknowledgeInterrupt) = EduRegister(base, EduInterruptStatus);
    edu_interrupt_count.fetch_add(1);
}

volatile uint64_t& EduWideRegister(uintptr_t base, uint32_t offset)
{
    return *reinterpret_cast<volatile uint64_t*>(base + offset);
}

bool WaitForEduInterrupt(uint32_t count)
{
    const uint64_t deadline = Time::TickCount() + EduInterruptWaitTicks;
    while (edu_interrupt_count.load() < count)
    {
        if (Time::TickCount() > deadline)
        {
            return false;
        }
    }
    return true;
}

bool RunEduDma(uintptr_t base, uint64_t source, uint64_t destination, uint64_t count,
               uint32_t command)
{
    EduWideRegister(base, EduDmaSource) = source;
    EduWideRegister(base, EduDmaDestination) = destination;
    EduWideRegister(base, EduDmaCount) = count;
    Memory::Dma::ProducerBarrier();
    EduRegister(base, EduDmaCommand) = command | EduDmaRun;
    // edu finishes a transfer from a timer 100 ms of virtual time later.
    const uint64_t deadline = Time::TickCount() + EduInterruptWaitTicks;
    while ((EduRegister(base, EduDmaCommand) & EduDmaRun) != 0)
    {
        if (Time::TickCount() > deadline)
        {
            return false;
        }
    }
    Memory::Dma::ConsumerBarrier();
    return true;
}

void CheckEduDma(uintptr_t base)
{
    Memory::Dma::Buffer outgoing;
    Memory::Dma::Buffer incoming;
    if (!Memory::Dma::Allocate(Memory::PageSize, EduDmaLimit, &outgoing) ||
        !Memory::Dma::Allocate(Memory::PageSize, EduDmaLimit, &incoming) ||
        outgoing.physical + outgoing.size > EduDmaLimit ||
        incoming.physical + incoming.size > EduDmaLimit)
    {
        Panic("PCI test could not allocate DMA buffers below the device's limit");
    }
    for (uint64_t offset = 0; offset < outgoing.size; ++offset)
    {
        if (outgoing.address[offset] != 0 || incoming.address[offset] != 0)
        {
            Panic("DMA buffers were not zeroed");
        }
        outgoing.address[offset] = static_cast<uint8_t>(offset * 7 + 3);
    }
    if (!RunEduDma(base, outgoing.physical, EduDmaWindow, outgoing.size, 0) ||
        !RunEduDma(base, EduDmaWindow, incoming.physical, incoming.size, EduDmaToHost))
    {
        Panic("edu DMA did not finish");
    }
    for (uint64_t offset = 0; offset < incoming.size; ++offset)
    {
        if (incoming.address[offset] != outgoing.address[offset])
        {
            Panic("DMA round trip returned different bytes");
        }
    }
    char message[96];
    if (!String::FormatTo(message, sizeof(message),
                          "KERN/PCI: DMA round trip passed with buffers at {} and {}\n",
                          outgoing.physical, incoming.physical))
    {
        Panic("PCI test message formatting failed");
    }
    Serial::Write(message);
    Memory::Dma::Free(outgoing);
    Memory::Dma::Free(incoming);

    Memory::Dma::Buffer refused;
    if (Memory::Dma::Allocate(Memory::PageSize, Memory::PageSize, &refused))
    {
        Panic("DMA allocation ignored its limit");
    }
    Serial::Write("KERN/PCI: DMA below the first frame refused\n");
}

} // namespace

void RunPciTests(const void* platform_data)
{
    Pci::ConfigSpace* config = Arch::Pci::Initialize(platform_data);
    EduFinder finder = {};
    if (config == nullptr)
    {
        Panic("PCI test needs a PCI host bridge");
    }
    Pci::Enumerate(*config, FindEdu, &finder);
    if (!finder.found)
    {
        Panic("PCI test needs the edu device");
    }
    Pci::Bar bar;
    if (!Pci::ReadBar(*config, finder.function, 0, &bar) || bar.is_io || bar.address == 0)
    {
        Panic("edu has no memory BAR");
    }
    const uintptr_t base = Memory::MapDevice(bar.address, bar.size);
    if (base == 0)
    {
        Panic("Could not map the edu registers");
    }
    Pci::EnableDevice(*config, finder.function, false);
    EduRegister(base, EduLiveness) = 0x12345678;
    if ((EduRegister(base, EduIdentification) & 0xFF) != 0xED ||
        EduRegister(base, EduLiveness) != ~0x12345678U)
    {
        Panic("edu did not answer its identification and liveness registers");
    }
    Serial::Write("KERN/PCI: edu answered\n");

#if defined(ARCH_aarch64)
    uint32_t intx;
    static uintptr_t intx_context;
    intx_context = base;
    if (!Arch::Pci::RouteIntx(finder.function, &intx) ||
        !Arch::Msi::RegisterIntx(intx, OnEduLevelInterrupt, &intx_context))
    {
        Panic("edu's INTx pin has no route");
    }
    EduRegister(base, EduRaiseInterrupt) = 1;
    if (!WaitForEduInterrupt(1))
    {
        Panic("INTx interrupt did not arrive");
    }
    Serial::Write("KERN/PCI: INTx delivered\n");
#endif

    const uint32_t before = edu_interrupt_count.load();
    Pci::MsiMessage message;
    if (!Arch::Msi::Allocate(OnEduInterrupt, nullptr, &message) ||
        !Pci::EnableMsi(*config, finder.function, message))
    {
        Panic("Could not set up an MSI for edu");
    }
    // The second one only arrives if the first was ended correctly.
    for (uint32_t round = 1; round <= 2; ++round)
    {
        EduRegister(base, EduRaiseInterrupt) = 1;
        if (!WaitForEduInterrupt(before + round) || EduRegister(base, EduInterruptStatus) != 1)
        {
            Panic("MSI did not arrive");
        }
        EduRegister(base, EduAcknowledgeInterrupt) = 1;
    }
    char line[64];
    if (!String::FormatTo(line, sizeof(line), "KERN/PCI: MSI delivered with data {}\n",
                          message.data))
    {
        Panic("PCI test message formatting failed");
    }
    Serial::Write(line);

    CheckEduDma(base);
    Serial::Write("KERN/PCI: tests passed\n");
}

namespace
{

void TriggerException()
{
#if defined(ARCH_x86_64)
    asm volatile("xor %%edx, %%edx\n\t"
                 "mov $1, %%eax\n\t"
                 "xor %%ecx, %%ecx\n\t"
                 "divl %%ecx"
                 :
                 :
                 : "rax", "rcx", "rdx", "cc");
#elif defined(ARCH_aarch64)
    asm volatile(".inst 0x00000000");
#endif
}

// The smoke test looks for these two names in the backtrace.
[[gnu::noinline]] void BacktraceTestInner(bool fault)
{
    if (fault)
    {
        TriggerException();
    }
    else
    {
        Panic("Intentional panic test");
    }
    asm volatile("");
}

[[gnu::noinline]] void BacktraceTestOuter(bool fault)
{
    BacktraceTestInner(fault);
    asm volatile("");
}

void RunInterruptTest(const void* platform_data)
{
    (void)platform_data;
#if defined(ARCH_x86_64)
    Arch::X86_64::RegisterInterruptHandler(0, OnPitInterrupt);
    Arch::X86_64::InitializeInterruptController();
    Arch::X86_64::StartPit(100);
    asm volatile("sti" ::: "memory");
    while (pit_interrupt_count == 0)
    {
        asm volatile("hlt" ::: "memory");
    }
    asm volatile("cli" ::: "memory");
    Serial::Write("KERN/IRQ: PIT interrupt acknowledged\n");
#elif defined(ARCH_aarch64)
    if (platform_data == nullptr)
    {
        Panic("AArch64 IRQ test requires a device tree");
    }
    const auto* dtb = static_cast<const uint8_t*>(platform_data);
    const uint32_t dtb_magic = (static_cast<uint32_t>(dtb[0]) << 24) |
                               (static_cast<uint32_t>(dtb[1]) << 16) |
                               (static_cast<uint32_t>(dtb[2]) << 8) | dtb[3];
    if (dtb_magic != 0xD00DFEED)
    {
        Panic("Limine provided an invalid device tree");
    }
    Arch::AArch64::RegisterInterruptHandler(0, OnGicInterrupt);
    if (!Arch::AArch64::InitializeInterruptController(dtb))
    {
        Panic("Unsupported AArch64 interrupt controller");
    }
    Arch::AArch64::TriggerSoftwareInterrupt(0);
    asm volatile("msr daifclr, #2" ::: "memory");
    while (gic_interrupt_count == 0)
    {
        asm volatile("wfi" ::: "memory");
    }
    asm volatile("msr daifset, #2" ::: "memory");
    Serial::Write("KERN/IRQ: GIC software interrupt acknowledged\n");
#endif
}

} // namespace

void Run(const void* platform_data)
{
    switch (SelectedMode())
    {
    case Mode::Scheduler:
        RunSchedulerTests(platform_data);
        break;
    case Mode::Timer:
        RunTimerTests(platform_data);
        break;
    case Mode::Memory:
        RunMemoryTests();
        break;
    case Mode::Panic:
        BacktraceTestOuter(false);
        break;
    case Mode::Exception:
        BacktraceTestOuter(true);
        break;
    case Mode::Interrupt:
        RunInterruptTest(platform_data);
        break;
    default:
        break;
    }
}

} // namespace FeatherOS::KernelTest