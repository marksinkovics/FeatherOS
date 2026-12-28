#ifndef FEATHEROS_SCHEDULER_H
#define FEATHEROS_SCHEDULER_H

#include "kernel/sync/spinlock.h"

#include <stdint.h>

namespace FeatherOS::Scheduler
{

using TaskId = uint32_t;
using TaskEntry = uint64_t (*)(void* context);

enum class TaskState : uint8_t
{
    Empty,
    Ready,
    Running,
    Blocked,
    Sleeping,
    Complete,
};

enum class TaskPriority : uint8_t
{
    Low,
    Normal,
    High,
};

// Identified by address only; waiters are tracked in the task table.
struct WaitQueue
{
};

// State that follows the running task rather than a lock; the boot task's serves any code that
// runs before there are tasks.
struct TaskLocal
{
    uint64_t filesystem_error;
    const void* held_volume;
    // The syscall the task is serving, for Perf's write attribution.
    const void* perf_process;
    uint64_t perf_syscall;
    uint64_t perf_length;
};

bool Initialize();
[[noreturn]] void RunSecondaryCpu();
bool CreateTask(TaskEntry entry, void* context, TaskId* task_id);
bool Yield();
// Fails early, without the task having exited, once interrupted(context) returns true; it is
// checked before waiting and after each wakeup, under the scheduler lock, so it must take no locks.
bool Wait(TaskId task_id, uint64_t* exit_status, bool (*interrupted)(const void*) = nullptr,
          const void* context = nullptr);
bool ReapTask(TaskId task_id);
bool SetPriority(TaskId task_id, TaskPriority priority);
void EnablePreemption();
void DisablePreemption();
void OnTimerTick(uint64_t tick);
uint64_t BusyTickCount(uint32_t cpu_index);
TaskState GetState(TaskId task_id);
TaskId CurrentTaskId();
TaskLocal& CurrentLocal();
// Timer ticks the task has run for, on any CPU, and the CPU it last ran on.
bool GetUsage(TaskId task_id, uint64_t* run_ticks, uint32_t* last_cpu);

// Returns at the deadline, after a WakeAll of the queue, after a WakeTask of the caller (including
// one posted since it last blocked), or spuriously; callers loop and recheck their condition.
void WaitOn(WaitQueue& queue, Sync::SpinLock& lock, uint64_t deadline_tick = 0) REQUIRES(lock);
void WakeAll(WaitQueue& queue);
// Ends a sleep or wait early; waiters treat it as a spurious wakeup and recheck their condition.
// A task that has not blocked yet keeps the wake-up for its next WaitOn, SleepUntil or Wait, so
// callers publish their condition before calling.
void WakeTask(TaskId task_id);
// Sleeps until the tick or a WakeTask, including an earlier one; callers that need the full time
// loop on the tick.
bool SleepUntil(uint64_t tick);

// Reactivates the running task's user address space, or the kernel's outside user tasks.
void ActivateCurrentAddressSpace();
void* CurrentUserContext();
void* SetCurrentUserContext(void* context);
uint64_t CurrentKernelStackTop();

} // namespace FeatherOS::Scheduler

#endif
