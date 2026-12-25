#ifndef FEATHEROS_ARCH_TRACE_REGISTERS_H
#define FEATHEROS_ARCH_TRACE_REGISTERS_H

#include "user/syscall_abi.h"

namespace FeatherOS::Arch::Trace
{

// `frame` is what the architecture's DeliverSignals passed to Process::HoldWhileStopped: the
// registers of a thread that is stopped on its way back to user mode.
void Capture(const void* frame, User::TraceRegisters* registers);
// Arms or clears the hardware single step in the frame: one instruction runs after the thread
// resumes.
void SetStep(void* frame, bool step);
// False, with the frame untouched, for a program counter or stack pointer in the kernel half.
// Only the flags a program may change are taken from registers.
bool Apply(void* frame, const User::TraceRegisters& registers);

} // namespace FeatherOS::Arch::Trace

#endif
