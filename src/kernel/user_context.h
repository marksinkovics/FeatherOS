#ifndef FEATHEROS_USER_CONTEXT_H
#define FEATHEROS_USER_CONTEXT_H

#include "kernel/signals.h"
#include "kernel/syscall.h"

#include <stdint.h>

namespace FeatherOS
{

// The user-entry assembly reads fields by offset; append new fields at the end.
struct UserExecutionContext
{
    uint64_t address_space_root_physical_address;
    uint64_t kernel_stack_pointer;
    uint64_t previous_kernel_stack_pointer;
    uint64_t exit_status;
    bool active;
    bool exit_requested;
    bool preemption_enabled;
    // Syscall services for this program; when null, only exit and serial output are available.
    const Syscall::Handlers* syscall_handlers;
    void* syscall_context;
    // The Process::UserProgram that owns this context.
    void* program;
    // Other CPUs may send signals; each is taken the next time the program returns to user mode.
    Signals::State signals;
    // Each thread of a process has its own context; the main thread is 1.
    uint64_t thread_id;
    // Set with exit_requested when ThreadExit ended only this thread, not the whole process.
    bool thread_exit_only;
    // Loaded into the thread pointer register before the thread first enters user mode.
    uint64_t thread_pointer;
    // Set while the process is stopped; the thread waits on its way back to user mode.
    volatile bool stopped;
    // The first argument of the syscall in progress, written back when a stop interrupted the
    // call and it starts again; a call may change it, as Sleep does to the time left.
    uint64_t restart_argument;
    // The architecture's register frame while the thread holds in HoldWhileStopped; read and
    // written by a tracer under the process lock, null otherwise.
    void* trace_frame = nullptr;
    // Set while a tracer has this thread single-stepping; cleared by the stop the step ends in.
    bool trace_step = false;
};

} // namespace FeatherOS

#endif
