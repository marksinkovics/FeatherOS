#ifndef FEATHEROS_USER_DEBUG_TRACEE_H
#define FEATHEROS_USER_DEBUG_TRACEE_H

#include "user/syscall_abi.h"

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace FeatherOS::Debug
{

// What differs between the two architectures; both tables exist on every host so the logic is
// tested for both.
struct ArchInfo
{
    uint32_t register_count;
    uint32_t pc;
    uint32_t sp;
    uint32_t fp;
    // The register that holds the return address at a function's first instruction, or
    // NoRegister when the call pushed it on the stack.
    uint32_t link;
    uint8_t breakpoint[4];
    size_t breakpoint_size;
    const char* const* names;
    // The index in the register file of each DWARF register number, in order.
    const uint8_t* dwarf_registers;
    uint32_t dwarf_register_count;
};

constexpr uint32_t NoRegister = UINT32_MAX;

const ArchInfo& ArchX86_64();
const ArchInfo& ArchAArch64();
const ArchInfo& NativeArch();

enum class StopKind
{
    Trap,
    Exited,
    Failed,
};

struct StopEvent
{
    StopKind kind;
    // The stop signal for a trap, the exit status for an exit, the error code for a failure.
    uint64_t value;
};

// The program under test. SystemTracee implements it with the Trace syscall; tests use a model.
class Tracee
{
public:
    virtual ~Tracee() = default;
    // Starts the program stopped before its first instruction.
    virtual bool Start(const std::string& command_line) = 0;
    virtual uint64_t ImageBase() = 0;
    // False when the registers are not available yet (before the first instruction).
    virtual bool GetRegisters(User::TraceRegisters* registers) = 0;
    virtual bool SetRegisters(const User::TraceRegisters& registers) = 0;
    virtual bool ReadMemory(uint64_t address, void* buffer, size_t length) = 0;
    // force also writes read-only pages (text).
    virtual bool WriteMemory(uint64_t address, const void* buffer, size_t length, bool force) = 0;
    virtual bool Continue() = 0;
    virtual bool Step() = 0;
    virtual StopEvent Wait() = 0;
    virtual void Kill() = 0;
    // Ends the program from another thread while Wait is blocked: only signals it, Wait then
    // reports the exit.
    virtual void Interrupt() {}
    // Attaches to a running process that need not be a child and waits until it has stopped.
    virtual bool Attach(uint64_t process)
    {
        (void)process;
        return false;
    }
    // Lets an attached process run on, untraced.
    virtual void Detach() {}
    // Thread IDs (1 is the main thread); false when the tracee has no thread list.
    virtual bool Threads(std::vector<uint32_t>* threads)
    {
        (void)threads;
        return false;
    }
    // The thread the register requests and Step use, and the thread of the last trap.
    virtual bool SelectThread(uint32_t thread)
    {
        (void)thread;
        return false;
    }
    virtual uint32_t SelectedThread()
    {
        return 1;
    }
};

} // namespace FeatherOS::Debug

#endif
