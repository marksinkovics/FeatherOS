#include "user/syscall.h"

#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace
{

using namespace FeatherOS;

int failures = 0;
int checks = 0;

void Check(bool condition, const char* name)
{
    ++checks;
    if (!condition)
    {
        printf("tracetest: FAIL %s\n", name);
        ++failures;
    }
}

volatile uint64_t marker = 0;

void* Spin(void*)
{
    while (marker != 42)
    {
        User::Sleep(2);
    }
    return nullptr;
}

[[gnu::noinline]] void Redirected()
{
    _exit(7);
}

uint64_t Trace(User::TraceRequest request, uint64_t process, User::TraceBlock block = {})
{
    return User::Trace(request, process, &block);
}

uint64_t Regs(User::TraceRequest request, uint64_t process, User::TraceRegisters* registers)
{
    User::TraceBlock block = {};
    block.buffer = reinterpret_cast<uint64_t>(registers);
    return User::Trace(request, process, &block);
}

uint64_t Memory(User::TraceRequest request, uint64_t process, uint64_t address, void* buffer,
                uint64_t length)
{
    User::TraceBlock block = {};
    block.address = address;
    block.buffer = reinterpret_cast<uint64_t>(buffer);
    block.length = length;
    return User::Trace(request, process, &block);
}

bool WaitStopped(uint64_t process, uint64_t* signal)
{
    return User::Wait(process, signal, User::WaitStopped) == User::WaitResultStopped;
}

// Returns the exit status, or UINT64_MAX - 1 when the wait failed.
uint64_t WaitExit(uint64_t process)
{
    uint64_t status = 0;
    return User::Wait(process, &status, 0) == User::WaitResultExited ? status : UINT64_MAX - 1;
}

struct LoopChild
{
    uint64_t process;
    uint64_t marker_address;
    uint64_t redirect_address;
};

bool StartLoop(LoopChild* child, const char* mode = "loop")
{
    int descriptors[2];
    if (pipe(descriptors) != 0)
    {
        return false;
    }
    char command[48];
    snprintf(command, sizeof(command), "tracetest child %s %d", mode, descriptors[1]);
    child->process = User::Spawn(command);
    uint64_t addresses[2] = {};
    close(descriptors[1]);
    const bool started = child->process < User::SyscallErrorBase &&
                         read(descriptors[0], addresses, sizeof(addresses)) ==
                             static_cast<ssize_t>(sizeof(addresses));
    close(descriptors[0]);
    child->marker_address = addresses[0];
    child->redirect_address = addresses[1];
    return started;
}

// Polls TraceStatus, the stop report of a tracer that is not the parent.
bool StatusReaches(uint64_t process, uint64_t wanted, User::TraceBlock* block)
{
    for (int attempt = 0; attempt < 400; ++attempt)
    {
        *block = {};
        if (User::Trace(User::TraceRequest::Status, process, block) == wanted)
        {
            return true;
        }
        User::Sleep(5);
    }
    return false;
}

int RunChild(const char* mode, int descriptor)
{
    if (strcmp(mode, "tracer") == 0)
    {
        User::TraceBlock block = {};
        return Trace(User::TraceRequest::Attach, static_cast<uint64_t>(descriptor)) == 0 &&
                       StatusReaches(static_cast<uint64_t>(descriptor), User::TraceStopped, &block)
                   ? 0
                   : 1;
    }
    if (strcmp(mode, "grand") == 0)
    {
        LoopChild inner = {};
        if (!StartLoop(&inner))
        {
            return 1;
        }
        const uint64_t id = inner.process;
        if (write(descriptor, &id, sizeof(id)) != static_cast<ssize_t>(sizeof(id)) ||
            Trace(User::TraceRequest::Attach, static_cast<uint64_t>(getppid())) !=
                User::SyscallErrorNotPermitted)
        {
            return 1;
        }
        uint64_t status = 0;
        User::Wait(inner.process, &status, 0);
        return 0;
    }
    if (strcmp(mode, "entry") == 0)
    {
        return 3;
    }
    if (strcmp(mode, "trap") == 0)
    {
#if defined(__x86_64__)
        asm volatile("int3");
#else
        asm volatile("brk #0");
#endif
        return 0;
    }
    const uint64_t addresses[2] = {reinterpret_cast<uint64_t>(&marker),
                                   reinterpret_cast<uint64_t>(&Redirected)};
    if (write(descriptor, addresses, sizeof(addresses)) != static_cast<ssize_t>(sizeof(addresses)))
    {
        return 1;
    }
    pthread_t thread;
    const bool threaded = strcmp(mode, "threads") == 0;
    if (threaded && pthread_create(&thread, nullptr, Spin, nullptr) != 0)
    {
        return 1;
    }
    Spin(nullptr);
    if (threaded)
    {
        pthread_join(thread, nullptr);
    }
    return 5;
}

#if defined(__x86_64__)
constexpr uint32_t PcIndex = User::TraceRip;
constexpr uint32_t SpIndex = User::TraceRsp;
#else
constexpr uint32_t PcIndex = User::TraceAArch64Pc;
constexpr uint32_t SpIndex = User::TraceAArch64Sp;
#endif

void SpawnedStopped()
{
    const uint64_t child = User::Spawn("tracetest child entry 0", User::SpawnTraced);
    Check(child < User::SyscallErrorBase, "entry: traced spawn");
    uint64_t signal = 0;
    Check(WaitStopped(child, &signal) && signal == User::SignalTrap,
          "entry: stopped with SIGTRAP before its first instruction");
    User::TraceRegisters registers = {};
    Check(Regs(User::TraceRequest::GetRegisters, child, &registers) == User::SyscallErrorBusy,
          "entry: no registers before the first instruction");
    uint8_t byte = 0;
    Check(Memory(User::TraceRequest::ReadMemory, child, 0, &byte, 1) ==
              User::SyscallErrorBadAddress,
          "entry: page 0 is not mapped");
    Check(Trace(User::TraceRequest::Continue, child) == 0, "entry: continue");
    Check(WaitExit(child) == 3, "entry: ran to its exit status");
}

#if defined(__x86_64__)
uint8_t BreakInstruction[] = {0xCC};
#else
uint8_t BreakInstruction[] = {0x00, 0x00, 0x20, 0xD4};
#endif

void Breakpoints()
{
    LoopChild child = {};
    Check(StartLoop(&child), "bp: started");
    Check(Trace(User::TraceRequest::Attach, child.process) == 0, "bp: attach");
    uint64_t signal = 0;
    Check(WaitStopped(child.process, &signal), "bp: stopped");
    User::TraceBlock block = {};
    const uint64_t base = User::Trace(User::TraceRequest::ImageBase, child.process, &block);
    Check(base != 0 && base < child.redirect_address, "bp: image base below the code");
    const uint64_t address = child.redirect_address;
    uint8_t original[sizeof(BreakInstruction)] = {};
    Check(Memory(User::TraceRequest::ReadMemory, child.process, address, original,
                 sizeof(original)) == 0,
          "bp: text read");
    Check(Memory(User::TraceRequest::WriteMemory, child.process, address, BreakInstruction,
                 sizeof(BreakInstruction)) == User::SyscallErrorBadAddress,
          "bp: text is read-only without TraceForce");
    block = {};
    block.address = address;
    block.buffer = reinterpret_cast<uint64_t>(BreakInstruction);
    block.length = sizeof(BreakInstruction);
    block.value = User::TraceForce;
    Check(User::Trace(User::TraceRequest::WriteMemory, child.process, &block) == 0,
          "bp: breakpoint written with TraceForce");
    User::TraceRegisters registers = {};
    Check(Regs(User::TraceRequest::GetRegisters, child.process, &registers) == 0, "bp: registers");
    registers.values[PcIndex] = address;
#if defined(__x86_64__)
    registers.values[SpIndex] = (registers.values[SpIndex] & ~15ULL) - 8;
#else
    registers.values[SpIndex] &= ~15ULL;
#endif
    Check(Regs(User::TraceRequest::SetRegisters, child.process, &registers) == 0,
          "bp: pc moved to the function");
    Check(Trace(User::TraceRequest::Continue, child.process) == 0, "bp: continue");
    Check(WaitStopped(child.process, &signal) && signal == User::SignalTrap,
          "bp: stopped with SIGTRAP");
    User::TraceRegisters hit = {};
    Check(Regs(User::TraceRequest::GetRegisters, child.process, &hit) == 0 &&
              hit.values[PcIndex] == address,
          "bp: the program counter is at the breakpoint");
    block.buffer = reinterpret_cast<uint64_t>(original);
    Check(User::Trace(User::TraceRequest::WriteMemory, child.process, &block) == 0,
          "bp: original instruction restored");
    Check(Trace(User::TraceRequest::Step, child.process) == 0, "bp: step");
    Check(WaitStopped(child.process, &signal) && signal == User::SignalTrap, "bp: step stopped");
    User::TraceRegisters stepped = {};
    Check(Regs(User::TraceRequest::GetRegisters, child.process, &stepped) == 0 &&
              stepped.values[PcIndex] > address && stepped.values[PcIndex] <= address + 16,
          "bp: one instruction ran");
    Check(Trace(User::TraceRequest::Continue, child.process) == 0, "bp: continue to the end");
    Check(WaitExit(child.process) == 7, "bp: ran the function to its exit");

    const uint64_t untraced = User::Spawn("tracetest child trap 0");
    Check(WaitExit(untraced) == User::ExitStatusFault,
          "bp: a trap without a tracer ends the program");
}

void StepFromStart()
{
    const uint64_t child = User::Spawn("tracetest child entry 0", User::SpawnTraced);
    uint64_t signal = 0;
    Check(WaitStopped(child, &signal), "step start: stopped");
    Check(Trace(User::TraceRequest::Step, child) == User::SyscallErrorBusy,
          "step start: no step before the first instruction");
    Check(Trace(User::TraceRequest::Continue, child) == 0, "step start: continue");
    Check(WaitExit(child) == 3, "step start: exit");
}

void MemoryAndRegisters()
{
    LoopChild child = {};
    Check(StartLoop(&child), "loop: started");
    Check(Trace(User::TraceRequest::Continue, child.process) == User::SyscallErrorNotPermitted,
          "loop: not traced yet");
    Check(Trace(User::TraceRequest::Attach, child.process) == 0, "loop: attach");
    uint64_t signal = 0;
    Check(WaitStopped(child.process, &signal) && signal == User::SignalStop,
          "loop: stopped by the attach");
    Check(Trace(User::TraceRequest::Attach, child.process) == User::SyscallErrorBusy,
          "loop: attached twice");
    Check(kill(static_cast<pid_t>(child.process), SIGCONT) == 0, "loop: SIGCONT sent");

    User::TraceRegisters before = {};
    Check(Regs(User::TraceRequest::GetRegisters, child.process, &before) == 0,
          "loop: registers read while SIGCONT did not resume it");
    Check(before.values[PcIndex] != 0 && before.values[PcIndex] < 0x800000000000ULL &&
              before.values[SpIndex] != 0 && before.values[SpIndex] < 0x800000000000ULL,
          "loop: pc and sp are user addresses");
    Check(Regs(User::TraceRequest::SetRegisters, child.process, &before) == 0,
          "loop: registers written back");
    User::TraceRegisters after = {};
    Check(Regs(User::TraceRequest::GetRegisters, child.process, &after) == 0 &&
              memcmp(&before, &after, sizeof(before)) == 0,
          "loop: registers unchanged by writing them back");
    User::TraceRegisters bad = before;
    bad.values[PcIndex] = 0xFFFF800000000000ULL;
    Check(Regs(User::TraceRequest::SetRegisters, child.process, &bad) ==
              User::SyscallErrorInvalidArgument,
          "loop: a kernel pc is refused");

    uint64_t value = 1;
    Check(Memory(User::TraceRequest::ReadMemory, child.process, child.marker_address, &value,
                 sizeof(value)) == 0 &&
              value == 0,
          "loop: marker reads 0");
    value = 42;
    Check(Memory(User::TraceRequest::WriteMemory, child.process, child.marker_address, &value,
                 sizeof(value)) == 0,
          "loop: marker written");
    value = 0;
    Check(Memory(User::TraceRequest::ReadMemory, child.process, child.marker_address, &value,
                 sizeof(value)) == 0 &&
              value == 42,
          "loop: marker reads 42");
    Check(Memory(User::TraceRequest::ReadMemory, child.process, child.marker_address, &value,
                 User::MaximumTraceTransfer + 1) == User::SyscallErrorInvalidArgument,
          "loop: transfer above the limit");
    Check(Trace(User::TraceRequest::Continue, child.process) == 0, "loop: continue");
    Check(Memory(User::TraceRequest::ReadMemory, child.process, child.marker_address, &value,
                 sizeof(value)) == User::SyscallErrorWouldBlock,
          "loop: memory needs a stopped child");
    Check(WaitExit(child.process) == 5, "loop: saw the written marker and exited 5");
}

void Redirect()
{
    LoopChild child = {};
    Check(StartLoop(&child), "redirect: started");
    Check(Trace(User::TraceRequest::Attach, child.process) == 0, "redirect: attach");
    uint64_t signal = 0;
    Check(WaitStopped(child.process, &signal), "redirect: stopped");
    User::TraceRegisters registers = {};
    Check(Regs(User::TraceRequest::GetRegisters, child.process, &registers) == 0,
          "redirect: registers read");
    registers.values[PcIndex] = child.redirect_address;
#if defined(__x86_64__)
    registers.values[SpIndex] = (registers.values[SpIndex] & ~15ULL) - 8;
#else
    registers.values[SpIndex] &= ~15ULL;
#endif
    Check(Regs(User::TraceRequest::SetRegisters, child.process, &registers) == 0,
          "redirect: pc moved");
    Check(Trace(User::TraceRequest::Continue, child.process) == 0, "redirect: continue");
    Check(WaitExit(child.process) == 7, "redirect: ran the function it was sent to");
}

void DetachAndSignal()
{
    LoopChild child = {};
    Check(StartLoop(&child), "detach: started");
    Check(Trace(User::TraceRequest::Attach, child.process) == 0, "detach: attach");
    uint64_t signal = 0;
    Check(WaitStopped(child.process, &signal), "detach: stopped");
    Check(Trace(User::TraceRequest::Detach, child.process) == 0, "detach: detach");
    User::TraceRegisters registers = {};
    Check(Regs(User::TraceRequest::GetRegisters, child.process, &registers) ==
              User::SyscallErrorNotPermitted,
          "detach: untraced again");
    Check(Trace(User::TraceRequest::Attach, child.process) == 0, "detach: attach again");
    Check(WaitStopped(child.process, &signal), "detach: stopped again");
    User::TraceBlock block = {};
    block.value = User::SignalKill;
    Check(User::Trace(User::TraceRequest::Continue, child.process, &block) == 0,
          "detach: continue with SIGKILL");
    Check(WaitExit(child.process) == User::ExitStatusSignalBase + User::SignalKill,
          "detach: killed by the signal given on continue");
}

void Threads()
{
    LoopChild child = {};
    Check(StartLoop(&child, "threads"), "threads: started");
    Check(Trace(User::TraceRequest::Attach, child.process) == 0, "threads: attach");
    uint64_t signal = 0;
    Check(WaitStopped(child.process, &signal), "threads: stopped");
    uint32_t ids[4] = {};
    User::TraceBlock block = {};
    block.buffer = reinterpret_cast<uint64_t>(ids);
    block.length = 4;
    Check(User::Trace(User::TraceRequest::Threads, child.process, &block) == 2 && ids[0] == 1 &&
              ids[1] >= 2,
          "threads: the main thread and one more");
    User::TraceRegisters registers = {};
    block = {};
    block.buffer = reinterpret_cast<uint64_t>(&registers);
    block.thread = ids[1];
    Check(User::Trace(User::TraceRequest::GetRegisters, child.process, &block) == 0 &&
              registers.values[PcIndex] != 0,
          "threads: registers of the second thread");
    block = {};
    block.thread = ids[1];
    block.address = User::TraceOnlyThread;
    Check(User::Trace(User::TraceRequest::Step, child.process, &block) == 0, "threads: step it");
    Check(WaitStopped(child.process, &signal) && signal == User::SignalTrap,
          "threads: step stopped");
    block = {};
    Check(User::Trace(User::TraceRequest::Status, child.process, &block) == User::TraceStopped &&
              block.thread == ids[1],
          "threads: the trapping thread is reported");
    block = {};
    block.thread = 99;
    Check(User::Trace(User::TraceRequest::Step, child.process, &block) ==
              User::SyscallErrorInvalidArgument,
          "threads: no such thread");
    uint64_t value = 42;
    Check(Memory(User::TraceRequest::WriteMemory, child.process, child.marker_address, &value,
                 sizeof(value)) == 0,
          "threads: marker written");
    Check(Trace(User::TraceRequest::Continue, child.process) == 0, "threads: continue");
    Check(WaitExit(child.process) == 5, "threads: both threads ended");
}

void NotChild()
{
    int descriptors[2];
    Check(pipe(descriptors) == 0, "other: pipe");
    char command[48];
    snprintf(command, sizeof(command), "tracetest child grand %d", descriptors[1]);
    const uint64_t middle = User::Spawn(command);
    close(descriptors[1]);
    uint64_t other = 0;
    Check(read(descriptors[0], &other, sizeof(other)) == static_cast<ssize_t>(sizeof(other)),
          "other: grandchild started");
    close(descriptors[0]);
    User::TraceBlock block = {};
    Check(Trace(User::TraceRequest::Attach, other) == 0, "other: attach to a grandchild");
    Check(StatusReaches(other, User::TraceStopped, &block) && block.value == User::SignalStop,
          "other: stopped, seen by status");
    User::TraceRegisters registers = {};
    Check(Regs(User::TraceRequest::GetRegisters, other, &registers) == 0 &&
              registers.values[PcIndex] != 0,
          "other: registers");
    Check(Trace(User::TraceRequest::Attach, other) == User::SyscallErrorBusy,
          "other: already traced");
    Check(Trace(User::TraceRequest::Status, middle) == User::SyscallErrorNotPermitted,
          "other: status of a child that is not traced");
    Check(Trace(User::TraceRequest::Detach, other) == 0, "other: detach");
    Check(Trace(User::TraceRequest::Status, other) == User::SyscallErrorNotPermitted,
          "other: status after detach");
    Check(kill(static_cast<pid_t>(other), SIGKILL) == 0, "other: kill the grandchild");
    Check(WaitExit(middle) == 0, "other: its parent refused to trace its own parent");
}

void TracerExit()
{
    LoopChild child = {};
    Check(StartLoop(&child), "tracer exit: started");
    char command[48];
    snprintf(command, sizeof(command), "tracetest child tracer %llu",
             static_cast<unsigned long long>(child.process));
    const uint64_t tracer = User::Spawn(command);
    Check(WaitExit(tracer) == 0, "tracer exit: a sibling traced it and exited");
    Check(Trace(User::TraceRequest::Attach, child.process) == 0, "tracer exit: free to attach");
    uint64_t signal = 0;
    Check(WaitStopped(child.process, &signal), "tracer exit: stopped");
    uint64_t value = 42;
    Check(Memory(User::TraceRequest::WriteMemory, child.process, child.marker_address, &value,
                 sizeof(value)) == 0,
          "tracer exit: marker written");
    Check(Trace(User::TraceRequest::Continue, child.process) == 0, "tracer exit: continue");
    Check(WaitExit(child.process) == 5, "tracer exit: it ran on");
}

void Refusals()
{
    Check(Trace(User::TraceRequest::Attach, User::ProcessId()) == User::SyscallErrorNotChild,
          "refuse: itself");
    Check(Trace(User::TraceRequest::Attach, 1) == User::SyscallErrorNotChild, "refuse: init");
    Check(Trace(User::TraceRequest::Attach, 1ULL << 40) == User::SyscallErrorNotChild,
          "refuse: no such process");
    Check(Trace(static_cast<User::TraceRequest>(99), User::ProcessId()) ==
              User::SyscallErrorNotChild,
          "refuse: request on itself");
    User::TraceBlock block = {};
    block.reserved = 1;
    Check(User::Trace(User::TraceRequest::Attach, 1, &block) == User::SyscallErrorInvalidArgument,
          "refuse: reserved block field");
    Check(User::Trace(User::TraceRequest::Attach, 1, nullptr) == User::SyscallErrorBadAddress,
          "refuse: no block");

    if (geteuid() != 0)
    {
        return;
    }
    User::SpawnRequest request = {};
    request.flags = User::SpawnSetIdentity;
    request.user = 1000;
    request.group = 1000;
    request.file_mask = 022;
    int descriptors[2];
    Check(pipe(descriptors) == 0, "refuse: pipe");
    char command[48];
    snprintf(command, sizeof(command), "tracetest child loop %d", descriptors[1]);
    const uint64_t child = User::SpawnWith(command, &request);
    Check(child < User::SyscallErrorBase, "refuse: child as user 1000");
    close(descriptors[1]);
    Check(Trace(User::TraceRequest::Attach, child) == User::SyscallErrorNotPermitted,
          "refuse: a child with another uid");
    request.flags |= User::SpawnTraced;
    Check(User::SpawnWith("tracetest child entry 0", &request) == User::SyscallErrorNotPermitted,
          "refuse: a traced spawn with another uid");
    close(descriptors[0]);
    Check(kill(static_cast<pid_t>(child), SIGKILL) == 0, "refuse: kill the child");
    Check(WaitExit(child) == User::ExitStatusSignalBase + User::SignalKill,
          "refuse: the child was killed");
}

} // namespace

int main(int argc, char** argv)
{
    if (argc >= 4 && strcmp(argv[1], "child") == 0)
    {
        return RunChild(argv[2], static_cast<int>(strtol(argv[3], nullptr, 10)));
    }
    SpawnedStopped();
    Breakpoints();
    StepFromStart();
    MemoryAndRegisters();
    Redirect();
    DetachAndSignal();
    Threads();
    NotChild();
    TracerExit();
    Refusals();
    if (failures != 0)
    {
        return 1;
    }
    printf("tracetest: ok, %d checks of trace stop, registers, memory, signals and refusals\n",
           checks);
    return 0;
}
