#ifndef FEATHEROS_BACKTRACE_H
#define FEATHEROS_BACKTRACE_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS
{
struct UserExecutionContext;
}

namespace FeatherOS::Backtrace
{

constexpr size_t MaximumFrames = 32;

// Memory the frame walker may read; both ends are inclusive of whole frames only.
struct StackWindow
{
    uint64_t low;
    uint64_t high;
};

// Follows the frame-pointer chain (saved frame pointer at [fp], return address at [fp + 8], on
// x86-64 and AArch64 alike) and stores the return addresses. Stops at the window, a misaligned
// pointer, a chain that does not grow or at capacity.
size_t WalkFrames(uint64_t frame_pointer, StackWindow window, uint64_t* addresses, size_t capacity);

// Window for a kernel frame pointer, or false when it is not a kernel address.
bool KernelWindow(uint64_t frame_pointer, StackWindow* window);

// Print "KERN/BACKTRACE" lines. A second call for the same panic prints nothing.
void PrintFault(uint64_t instruction_pointer, uint64_t link_register, uint64_t frame_pointer);
void PrintCurrent();

// One "KERN/USERFAULT" line and the return addresses of the user frame-pointer chain, for a user
// program that a CPU fault or a fatal signal is about to end, and a record for /proc/crashes
// (crash_log.h). The user memory is read through the copy path.
void PrintUserFault(UserExecutionContext* context, uint64_t program_counter, uint64_t stack_pointer,
                    uint64_t frame_pointer, uint64_t link_register, uint64_t fault_address,
                    int signal = 11);
// Whether a program ended by this signal counts as a crash.
bool IsCrashSignal(int signal);

} // namespace FeatherOS::Backtrace

#endif
