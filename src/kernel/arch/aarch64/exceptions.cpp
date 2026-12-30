#include "exceptions.h"

#include "kernel/arch/floating_point.h"
#include "kernel/arch/serial.h"
#include "kernel/arch/trace_registers.h"
#include "kernel/backtrace.h"
#include "kernel/exception.h"
#include "kernel/perf.h"
#include "kernel/process.h"
#include "kernel/panic.h"
#include "kernel/scheduler.h"
#include "kernel/string/memory_functions.h"
#include "kernel/syscall.h"
#include "kernel/user_context.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Arch::AArch64
{
namespace
{

struct ExceptionContext
{
    uint64_t registers[31];
    uint64_t esr;
    uint64_t far;
    uint64_t elr;
    uint64_t spsr;
};

// The frame aarch64_irq_common saves.
struct InterruptContext
{
    uint64_t registers[31];
    uint64_t elr;
    uint64_t spsr;
};

uint64_t WriteSyscallCharacter(void*, char character)
{
    const char output[] = {character, '\0'};
    FeatherOS::Serial::Write(output);
    return 0;
}

constexpr FeatherOS::Syscall::Handlers SerialSyscallHandlers = {.write_character =
                                                                    WriteSyscallCharacter};

} // namespace

extern "C" uint8_t aarch64_exception_vectors[];
extern "C" void aarch64_enter_user(uint64_t entry_point, uint64_t stack_pointer,
                                   uint64_t argument_pointer,
                                   FeatherOS::UserExecutionContext* user_context);
extern "C" void aarch64_user_test_return();

void InitializeExceptions()
{
    uint64_t current_el;
    asm volatile("mrs %0, CurrentEL" : "=r"(current_el));
    if ((current_el & 0xC) != 0x4)
    {
        FeatherOS::Panic("AArch64 exception setup requires EL1");
    }

    // Limine enters on SP_EL0 (and leaves SP_EL1 zero on secondary CPUs). Exceptions always push
    // onto SP_EL1, so the kernel moves its stack there; then every frame lands on the current
    // task's kernel stack, and SP_EL0 only ever holds user stack pointers.
    uint64_t stack_select;
    asm volatile("mrs %0, SPSel" : "=r"(stack_select));
    if (stack_select == 0)
    {
        asm volatile("mov x9, sp\n\tmsr SPSel, #1\n\tmov sp, x9" ::: "x9", "memory");
    }

    const uint64_t vector_address = reinterpret_cast<uint64_t>(aarch64_exception_vectors);
    asm volatile("msr VBAR_EL1, %0\n\tisb" : : "r"(vector_address) : "memory");
}

void InitializeSecondaryCpu(uint32_t)
{
    InitializeExceptions();
    // Drop translations cached before the kernel edited the shared page tables.
    asm volatile("dsb ishst\n\ttlbi vmalle1\n\tdsb nsh\n\tisb" ::: "memory");
}

bool RunUserTest(uint64_t entry_point, uint64_t stack_pointer, uint64_t argument_pointer,
                 FeatherOS::UserExecutionContext* user_context)
{
    if (user_context == nullptr)
    {
        return false;
    }
    user_context->kernel_stack_pointer = 0;
    user_context->exit_status = UINT64_MAX;
    user_context->active = true;
    user_context->exit_requested = false;
    user_context->thread_exit_only = false;
    FeatherOS::Scheduler::SetCurrentUserContext(user_context);
    aarch64_enter_user(entry_point, stack_pointer, argument_pointer, user_context);
    user_context->active = false;
    FeatherOS::Scheduler::SetCurrentUserContext(nullptr);
    return user_context->exit_status == 0;
}

namespace
{

// Makes the exception return resume aarch64_user_test_return in EL1, which ends the program.
void ReturnToKernel(FeatherOS::UserExecutionContext* user_context, uint64_t* x0, uint64_t* elr,
                    uint64_t* spsr)
{
    *x0 = reinterpret_cast<uint64_t>(user_context);
    *elr = reinterpret_cast<uint64_t>(aarch64_user_test_return);
    *spsr = (*spsr & ~0xFULL) | 0x5;
}

// The condition flags, NZCV, are all a program may change in PSTATE.
constexpr uint64_t UserPstate = 0xF0000000;
// Offsets of FPCR and FPSR in the saved floating-point state, and their defined bits; writing
// others is unpredictable.
constexpr uint32_t ControlOffset = 512;
constexpr uint32_t StatusOffset = 520;
constexpr uint64_t ControlMask = 0x07FF9F00;
constexpr uint64_t StatusMask = 0xF800009F;
// AAPCS64 has no red zone, but leaving one costs little and protects code that assumes one.
constexpr uint64_t RedZone = 128;
// svc #0; ELR points past it.
constexpr uint64_t SyscallInstructionSize = 4;

// What a signal handler's frame keeps on the user stack, below the interrupted stack pointer.
struct SignalFrame
{
    uint64_t signal;
    uint64_t saved_mask;
    uint64_t registers[31];
    uint64_t stack_pointer;
    uint64_t program_counter;
    uint64_t pstate;
    FeatherOS::Arch::FloatingPoint::State floating_point;
};

// hardening.cpp doctors this layout.
static_assert(offsetof(SignalFrame, stack_pointer) == 264);
static_assert(offsetof(SignalFrame, program_counter) == 272);
static_assert(offsetof(SignalFrame, pstate) == 280);
static_assert(offsetof(SignalFrame, floating_point) == 288);
static_assert(sizeof(SignalFrame) == 816);

uint64_t UserStackPointer()
{
    uint64_t value;
    asm volatile("mrs %0, sp_el0" : "=r"(value));
    return value;
}

void SetUserStackPointer(uint64_t value)
{
    asm volatile("msr sp_el0, %0" : : "r"(value));
}

uint64_t ReadSaved(const FeatherOS::Arch::FloatingPoint::State& state, uint32_t offset)
{
    uint64_t value = 0;
    for (uint32_t byte = 0; byte < 8; ++byte)
    {
        value |= static_cast<uint64_t>(state.bytes[offset + byte]) << (8 * byte);
    }
    return value;
}

void WriteSaved(FeatherOS::Arch::FloatingPoint::State* state, uint32_t offset, uint64_t value)
{
    for (uint32_t byte = 0; byte < 8; ++byte)
    {
        state->bytes[offset + byte] = static_cast<uint8_t>(value >> (8 * byte));
    }
}

void TerminateForSignal(FeatherOS::UserExecutionContext* user_context, int signal,
                        uint64_t* registers, uint64_t* elr, uint64_t* spsr)
{
    user_context->exit_status = FeatherOS::User::ExitStatusSignalBase + signal;
    user_context->exit_requested = true;
    ReturnToKernel(user_context, &registers[0], elr, spsr);
}

// Builds the handler's frame and points the return to EL0 at the handler, which is called with
// the signal number in x0 and returns to the restorer through x30.
bool EnterHandler(FeatherOS::UserExecutionContext* user_context, uint64_t* registers, uint64_t* elr,
                  uint64_t* spsr, const FeatherOS::Signals::Decision& decision)
{
    if (decision.action.handler >= FeatherOS::Process::UserAddressLimit)
    {
        return false;
    }
    SignalFrame frame;
    memset(&frame, 0, sizeof(frame));
    frame.signal = static_cast<uint64_t>(decision.signal);
    frame.saved_mask = decision.saved_mask;
    for (size_t index = 0; index < 31; ++index)
    {
        frame.registers[index] = registers[index];
    }
    frame.stack_pointer = UserStackPointer();
    frame.program_counter = *elr;
    frame.pstate = *spsr;
    FeatherOS::Arch::FloatingPoint::Save(&frame.floating_point);
    if (frame.stack_pointer < RedZone + sizeof(frame) + 16)
    {
        return false;
    }
    const uint64_t address = (frame.stack_pointer - RedZone - sizeof(frame)) & ~uint64_t{15};
    if (!FeatherOS::Process::CopyToCurrentUser(user_context, address, &frame, sizeof(frame)))
    {
        return false;
    }
    registers[0] = static_cast<uint64_t>(decision.signal);
    registers[1] = 0;
    registers[2] = 0;
    registers[30] = decision.action.restorer;
    *elr = decision.action.handler;
    SetUserStackPointer(address);
    return true;
}

// What a tracer reads and writes of a thread held in DeliverSignals. The user stack pointer is
// SP_EL0, which a context switch saves, so the hold keeps its own copy.
struct TraceFrame
{
    uint64_t* registers;
    uint64_t* elr;
    uint64_t* spsr;
    uint64_t stack_pointer;
};

// Every return to EL0 passes here: the program takes its next signal, which may end it. A
// stopped program waits here until it continues. syscall_interrupted means the syscall failed
// with SyscallErrorInterrupted; if only a stop interrupted it, it starts again.
void DeliverPendingSignals(FeatherOS::UserExecutionContext* user_context, uint64_t* registers,
                           uint64_t* elr, uint64_t* spsr, bool syscall_interrupted)
{
    if ((*spsr & 0xF) != 0 || user_context == nullptr || !user_context->active ||
        user_context->exit_requested)
    {
        return;
    }
    bool took_stop = false;
    const uint64_t entry_elr = *elr;
    FeatherOS::Signals::Decision decision;
    for (;;)
    {
        TraceFrame trace_frame = {registers, elr, spsr, UserStackPointer()};
        if (FeatherOS::Process::HoldWhileStopped(user_context, &trace_frame) &&
            trace_frame.stack_pointer != UserStackPointer())
        {
            SetUserStackPointer(trace_frame.stack_pointer);
        }
        decision = FeatherOS::Process::TakeSignal(user_context);
        if (decision.kind != FeatherOS::Signals::DecisionKind::Stop)
        {
            break;
        }
        took_stop = true;
    }
    // x8 still holds the syscall number. A tracer that moved the pc has chosen where it resumes.
    if (decision.kind == FeatherOS::Signals::DecisionKind::None && took_stop &&
        syscall_interrupted && *elr == entry_elr)
    {
        registers[0] = user_context->restart_argument;
        *elr -= SyscallInstructionSize;
    }
    if (decision.kind == FeatherOS::Signals::DecisionKind::Terminate)
    {
        if (FeatherOS::Backtrace::IsCrashSignal(decision.signal))
        {
            FeatherOS::Backtrace::PrintUserFault(user_context, *elr, UserStackPointer(),
                                                 registers[29], registers[30], 0, decision.signal);
        }
        TerminateForSignal(user_context, decision.signal, registers, elr, spsr);
    }
    // A program whose stack cannot hold the frame cannot run the handler.
    else if (decision.kind == FeatherOS::Signals::DecisionKind::Handle &&
             !EnterHandler(user_context, registers, elr, spsr, decision))
    {
        TerminateForSignal(user_context, FeatherOS::User::SignalSegmentationFault, registers, elr,
                           spsr);
    }
}

// MDSCR_EL1 is per CPU, so a thread that does not step must not inherit another's step enable.
void SetSoftwareStep(bool enable)
{
    uint64_t mdscr;
    asm volatile("mrs %0, mdscr_el1" : "=r"(mdscr));
    const uint64_t wanted = enable ? (mdscr | 1) : (mdscr & ~1ULL);
    if (wanted != mdscr)
    {
        asm volatile("msr oslar_el1, xzr\n msr mdscr_el1, %0\n isb" : : "r"(wanted));
    }
}

void DeliverSignals(FeatherOS::UserExecutionContext* user_context, uint64_t* registers,
                    uint64_t* elr, uint64_t* spsr, bool syscall_interrupted = false)
{
    DeliverPendingSignals(user_context, registers, elr, spsr, syscall_interrupted);
    if ((*spsr & 0xF) == 0 && user_context != nullptr)
    {
        SetSoftwareStep(user_context->trace_step);
    }
}

// Puts back what the frame saved, refusing what a program could use to leave EL0: kernel
// addresses, PSTATE bits other than the condition flags, and undefined FPCR and FPSR bits.
bool ReturnFromSignal(FeatherOS::UserExecutionContext* user_context, uint64_t* registers,
                      uint64_t* elr, uint64_t* spsr)
{
    SignalFrame frame;
    // The handler returned to the restorer, so the stack pointer is where the frame was built.
    const uint64_t address = UserStackPointer();
    if (!FeatherOS::Process::CopyFromCurrentUser(user_context, address, &frame, sizeof(frame)) ||
        frame.program_counter >= FeatherOS::Process::UserAddressLimit ||
        frame.stack_pointer >= FeatherOS::Process::UserAddressLimit)
    {
        return false;
    }
    for (size_t index = 0; index < 31; ++index)
    {
        registers[index] = frame.registers[index];
    }
    *elr = frame.program_counter;
    *spsr = (*spsr & ~UserPstate) | (frame.pstate & UserPstate);
    SetUserStackPointer(frame.stack_pointer);
    WriteSaved(&frame.floating_point, ControlOffset,
               ReadSaved(frame.floating_point, ControlOffset) & ControlMask);
    WriteSaved(&frame.floating_point, StatusOffset,
               ReadSaved(frame.floating_point, StatusOffset) & StatusMask);
    FeatherOS::Arch::FloatingPoint::Restore(&frame.floating_point);
    FeatherOS::Signals::RestoreMask(&user_context->signals, frame.saved_mask);
    return true;
}

} // namespace

extern "C" void FeatherOS_AArch64_InterruptReturn(InterruptContext* context)
{
    if ((context->spsr & 0xF) == 0)
    {
        FeatherOS::Process::SampleUser(static_cast<FeatherOS::UserExecutionContext*>(
                                           FeatherOS::Scheduler::CurrentUserContext()),
                                       context->elr, context->registers[29]);
    }
    else
    {
        FeatherOS::Perf::SampleKernel(context->elr);
    }
    DeliverSignals(
        static_cast<FeatherOS::UserExecutionContext*>(FeatherOS::Scheduler::CurrentUserContext()),
        context->registers, &context->elr, &context->spsr);
}

extern "C" void FeatherOS_AArch64_ExceptionDispatch(ExceptionContext* context)
{
    const uint64_t exception_class = (context->esr >> 26) & 0x3F;
    const bool from_el0 = (context->spsr & 0xF) == 0;
    auto* user_context =
        static_cast<FeatherOS::UserExecutionContext*>(FeatherOS::Scheduler::CurrentUserContext());
    if (user_context != nullptr && user_context->active && from_el0 && exception_class == 0x15)
    {
        const FeatherOS::Syscall::Handlers& handlers = user_context->syscall_handlers != nullptr
                                                           ? *user_context->syscall_handlers
                                                           : SerialSyscallHandlers;
        user_context->restart_argument = context->registers[0];
        const FeatherOS::Syscall::Result result = FeatherOS::Syscall::Dispatch(
            {context->registers[8],
             {context->registers[0], context->registers[1], context->registers[2]}},
            handlers, user_context->syscall_context);
        if (result.action == FeatherOS::Syscall::Action::Return)
        {
            context->registers[0] = result.value;
            DeliverSignals(user_context, context->registers, &context->elr, &context->spsr,
                           result.value == FeatherOS::User::SyscallErrorInterrupted);
            return;
        }
        if (result.action == FeatherOS::Syscall::Action::SignalReturn)
        {
            if (!ReturnFromSignal(user_context, context->registers, &context->elr, &context->spsr))
            {
                TerminateForSignal(user_context, FeatherOS::User::SignalSegmentationFault,
                                   context->registers, &context->elr, &context->spsr);
                return;
            }
            DeliverSignals(user_context, context->registers, &context->elr, &context->spsr);
            return;
        }
        const bool exit = result.action == FeatherOS::Syscall::Action::Exit ||
                          result.action == FeatherOS::Syscall::Action::ExitThread;
        user_context->exit_status = exit ? result.value : FeatherOS::User::ExitStatusFault;
        user_context->thread_exit_only = result.action == FeatherOS::Syscall::Action::ExitThread;
        user_context->exit_requested = true;
        ReturnToKernel(user_context, &context->registers[0], &context->elr, &context->spsr);
        return;
    }
    if (user_context != nullptr && user_context->active && from_el0 && exception_class == 0x32 &&
        !user_context->trace_step)
    {
        // Stale step enable left on this CPU by another thread's step: the instruction did not
        // run, so retrying it with the enable cleared is all there is to do.
        SetSoftwareStep(false);
        return;
    }
    if (user_context != nullptr && user_context->active && from_el0 &&
        (exception_class == 0x3C || exception_class == 0x32) &&
        FeatherOS::Process::TraceTrap(user_context))
    {
        DeliverSignals(user_context, context->registers, &context->elr, &context->spsr);
        return;
    }
    if (user_context != nullptr && user_context->active && from_el0)
    {
        // A synchronous exception in EL0 terminates the program instead of the kernel.
        const uint64_t fault_status = context->esr & 0x3F;
        const bool translation_fault = fault_status >= 0x04 && fault_status <= 0x07;
        if ((exception_class == 0x24 || exception_class == 0x20) && translation_fault &&
            FeatherOS::Process::HandleUserPageFault(user_context, context->far))
        {
            return;
        }
        const bool permission_fault = fault_status >= 0x0D && fault_status <= 0x0F;
        const bool kernel_mapping_isolated =
            exception_class == 0x24 && permission_fault && context->far >= 0xFFFF800000000000;
        FeatherOS::Backtrace::PrintUserFault(user_context, context->elr, 0, context->registers[29],
                                             context->registers[30], context->far);
        user_context->exit_status = kernel_mapping_isolated
                                        ? FeatherOS::User::ExitStatusKernelAccessFault
                                        : FeatherOS::User::ExitStatusFault;
        user_context->exit_requested = true;
        ReturnToKernel(user_context, &context->registers[0], &context->elr, &context->spsr);
        return;
    }
    const char* name =
        exception_class == 0 ? "AArch64 undefined instruction" : "AArch64 synchronous exception";

    FeatherOS::ExceptionReport report;
    report.architecture = FeatherOS::ExceptionArchitecture::AArch64;
    report.name = name;
    report.vector = exception_class;
    report.instruction_pointer = context->elr;
    report.error_code = 0;
    report.syndrome = context->esr;
    report.fault_address = context->far;
    report.frame_pointer = context->registers[29];
    report.link_register = context->registers[30];
#if defined(FEATHEROS_KERNEL_TESTS)
    if (FeatherOS::TryRecoverTestException(&report))
    {
        context->elr = report.instruction_pointer;
        return;
    }
#endif
    FeatherOS::ReportFatalException(report);
}

} // namespace FeatherOS::Arch::AArch64
namespace FeatherOS::Arch::Trace
{

void Capture(const void* frame, User::TraceRegisters* registers)
{
    const auto* trace = static_cast<const AArch64::TraceFrame*>(frame);
    for (uint32_t index = 0; index < 31; ++index)
    {
        registers->values[index] = trace->registers[index];
    }
    registers->values[User::TraceAArch64Sp] = trace->stack_pointer;
    registers->values[User::TraceAArch64Pc] = *trace->elr;
    registers->values[User::TraceAArch64Pstate] = *trace->spsr;
}

void SetStep(void* frame, bool step)
{
    auto* trace = static_cast<AArch64::TraceFrame*>(frame);
    constexpr uint64_t PstateSs = 1ULL << 21;
    *trace->spsr = step ? (*trace->spsr | PstateSs) : (*trace->spsr & ~PstateSs);
}

bool Apply(void* frame, const User::TraceRegisters& registers)
{
    auto* trace = static_cast<AArch64::TraceFrame*>(frame);
    if (registers.values[User::TraceAArch64Pc] >= FeatherOS::Process::UserAddressLimit ||
        registers.values[User::TraceAArch64Sp] >= FeatherOS::Process::UserAddressLimit)
    {
        return false;
    }
    for (uint32_t index = 0; index < 31; ++index)
    {
        trace->registers[index] = registers.values[index];
    }
    trace->stack_pointer = registers.values[User::TraceAArch64Sp];
    *trace->elr = registers.values[User::TraceAArch64Pc];
    *trace->spsr = (*trace->spsr & ~AArch64::UserPstate) |
                   (registers.values[User::TraceAArch64Pstate] & AArch64::UserPstate);
    return true;
}

} // namespace FeatherOS::Arch::Trace
